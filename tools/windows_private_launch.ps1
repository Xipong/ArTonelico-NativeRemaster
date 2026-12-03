param([Parameter(Mandatory=$true)][string]$Config)
$ErrorActionPreference = 'Stop'
$cfg = Get-Content -LiteralPath $Config -Raw -Encoding UTF8 | ConvertFrom-Json
if ($cfg.environment) {
    foreach ($prop in $cfg.environment.PSObject.Properties) {
        [Environment]::SetEnvironmentVariable($prop.Name, [string]$prop.Value, 'Process')
    }
}
# No SwitchDesktop, foreground activation or injected input. The application
# creates its own real renderer HWND on a separate non-input Win32 desktop.
Add-Type -TypeDefinition @'
using System;
using System.ComponentModel;
using System.Collections.Generic;
using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Security.Principal;
using System.Text;
using System.Threading;
public static class ArTonelicoPrivateLaunch {
    [StructLayout(LayoutKind.Sequential)] struct SA {
        public int length; public IntPtr descriptor;
        [MarshalAs(UnmanagedType.Bool)] public bool inherit;
    }
    [StructLayout(LayoutKind.Sequential, CharSet=CharSet.Unicode)] struct SI {
        public int cb; public string reserved; public string desktop; public string title;
        public uint x,y,width,height,xchars,ychars,fill,flags;
        public ushort show,reservedBytes; public IntPtr reserved2,input,output,error;
    }
    [StructLayout(LayoutKind.Sequential)] struct PI {
        public IntPtr process,thread; public uint pid,tid;
    }
    public class Result {
        public uint pid,child_exit_code; public bool timed_out,cancelled; public string desktop;
        public double wall_seconds,cpu_seconds,render_gate_wait_seconds;
        public bool cpu_times_valid,render_gate_acquired,render_gate_abandoned;
        public string child_start_utc,child_end_utc;
        public long qpc_frequency_hz,qpc_create_begin,qpc_create_end,qpc_exit_observed;
        public Dictionary<string,string> inherited_diagnostics;
    }
    [StructLayout(LayoutKind.Sequential)] struct FT { public uint low,high; }
    [StructLayout(LayoutKind.Sequential)] struct JobBasicLimits {
        public long processTime,jobTime;
        public uint flags;
        public UIntPtr minWorkingSet,maxWorkingSet;
        public uint activeProcesses;
        public UIntPtr affinity;
        public uint priority,scheduling;
    }
    [StructLayout(LayoutKind.Sequential)] struct JobIoCounters {
        public ulong readOperations,writeOperations,otherOperations,readBytes,writeBytes,otherBytes;
    }
    [StructLayout(LayoutKind.Sequential)] struct JobLimits {
        public JobBasicLimits basic;
        public JobIoCounters io;
        public UIntPtr processMemory,jobMemory,peakProcessMemory,peakJobMemory;
    }
    const uint WaitTimeout=258;
    const uint CreateSuspended=0x00000004,CreateNoWindow=0x08000000;
    const uint KillOnJobClose=0x00002000;
    const int JobExtendedLimitInformation=9;
    [DllImport("kernel32.dll", SetLastError=true)]
    static extern bool GetProcessTimes(IntPtr process,out FT created,out FT exited,out FT kernel,out FT user);
    static ulong Ticks(FT value) { return ((ulong)value.high<<32)|value.low; }
    [DllImport("user32.dll", CharSet=CharSet.Unicode, SetLastError=true)]
    static extern IntPtr CreateDesktop(string name,IntPtr device,IntPtr mode,uint flags,uint access,IntPtr attrs);
    [DllImport("user32.dll", SetLastError=true)] static extern bool CloseDesktop(IntPtr desktop);
    [DllImport("kernel32.dll", CharSet=CharSet.Unicode, SetLastError=true)]
    static extern IntPtr CreateFile(string path,uint access,uint share,ref SA attrs,uint creation,uint flags,IntPtr template);
    [DllImport("kernel32.dll", CharSet=CharSet.Unicode, SetLastError=true)]
    static extern bool CreateProcess(string app,StringBuilder command,IntPtr pa,IntPtr ta,bool inherit,uint flags,
                                     IntPtr environment,string cwd,ref SI startup,out PI process);
    [DllImport("kernel32.dll", SetLastError=true)] static extern IntPtr CreateJobObject(IntPtr attrs,IntPtr name);
    [DllImport("kernel32.dll", SetLastError=true)] static extern bool SetInformationJobObject(IntPtr job,int kind,ref JobLimits limits,uint bytes);
    [DllImport("kernel32.dll", SetLastError=true)] static extern bool AssignProcessToJobObject(IntPtr job,IntPtr process);
    [DllImport("kernel32.dll", SetLastError=true)] static extern uint ResumeThread(IntPtr thread);
    [DllImport("kernel32.dll", SetLastError=true)] static extern uint WaitForSingleObject(IntPtr handle,uint millis);
    [DllImport("kernel32.dll", SetLastError=true)] static extern bool GetExitCodeProcess(IntPtr process,out uint code);
    [DllImport("kernel32.dll", SetLastError=true)] static extern bool TerminateProcess(IntPtr process,uint code);
    [DllImport("kernel32.dll")] static extern bool CloseHandle(IntPtr handle);
    [DllImport("shell32.dll", CharSet=CharSet.Unicode, SetLastError=true)]
    static extern IntPtr CommandLineToArgvW(string command,out int count);
    [DllImport("kernel32.dll")] static extern IntPtr LocalFree(IntPtr memory);
    static void Require(bool ok,string operation) {
        if (!ok) throw new Win32Exception(Marshal.GetLastWin32Error(),operation);
    }
    static void RequirePacedOrAuthorized(string command,bool allowUnpaced) {
        if (allowUnpaced) return;
        int count;
        IntPtr args=CommandLineToArgvW(command,out count);
        Require(args!=IntPtr.Zero,"CommandLineToArgvW");
        try {
            for (int i=1;i<count;i++) {
                string arg=Marshal.PtrToStringUni(Marshal.ReadIntPtr(args,i*IntPtr.Size));
                if (arg=="--no-limit")
                    throw new ArgumentException("Private launch with --no-limit requires JSON allow_unpaced: true. Use normal pacing for gameplay and timing checks.");
            }
        } finally { LocalFree(args); }
    }
    static string RenderGateName() {
        // The same Windows account can start probes from different WSL
        // distributions and sessions. The desktop GUID is per invocation.
        using (var identity=WindowsIdentity.GetCurrent())
            return "Global\\ArTonelicoPrivateRender-"+identity.User.Value;
    }
    static bool CancelRequested(string liveStatus) {
        return !String.IsNullOrEmpty(liveStatus) && System.IO.File.Exists(liveStatus+".cancel");
    }
    static bool AcquireRenderGate(Mutex gate,string liveStatus,int seconds,Stopwatch clock,Result result) {
        try {
            if (String.IsNullOrEmpty(liveStatus)) return gate.WaitOne(seconds*1000);
            while (!CancelRequested(liveStatus)) {
                var remaining=seconds*1000-clock.Elapsed.TotalMilliseconds;
                if (remaining<=0) break;
                if (gate.WaitOne((int)Math.Ceiling(Math.Min(100,remaining)))) return true;
            }
        } catch (AbandonedMutexException) {
            // WaitOne has granted ownership. Any child of the terminated
            // launcher belonged to a kill-on-close job.
            result.render_gate_abandoned=true;
            return true;
        }
        return false;
    }
    static Dictionary<string,string> InheritedDiagnostics() {
        var values=new Dictionary<string,string>();
        foreach (string name in new string[] {
            "AT1_SOURCE_ACK_ROUTE","AT1_SOURCE_ACK_WINDOW","AT1_HOST_PRESENT_TAIL",
            "AT1_GPU_LIVE_TRACE_MS","AT1_RENDER_TAIL_TRACE","AT1_HITCH_HISTORY_MS","AT1_NATIVE_IO_TRACE","AT1_MOTION_PRESENT_TRACE",
            "AT1_GPU_SUBMISSION_DEPTH_QA","AT1_HAL_PIPELINE_CACHE","AT1_VULKAN_EARLY_ACQUIRE_QA",
            "AT1_VULKAN_SOURCE_LEAD_QA","AT1_VULKAN_SOURCE_HANDOFF_QA","AT1_VULKAN_DISABLE_TITLE_TIMING_QA",
            "AT1_VULKAN_SOURCE_ENCODE_BEFORE_FENCE_QA","AT1_INPUT_EDGE_TRACE_QA","AT1_INPUT_MAP_KEY_FRAME_QA"
        }) {
            string value=Environment.GetEnvironmentVariable(name);
            if (value!=null) values[name]=value.Length<=256 ? value : "<oversized>";
        }
        return values;
    }
    static long QpcSample() {
        return Stopwatch.IsHighResolution ? Stopwatch.GetTimestamp() : 0;
    }
    public static Result Run(string exe,string command,string cwd,string log,int seconds,string liveStatus,bool allowUnpaced) {
        if (seconds < 1 || seconds > 3600) throw new ArgumentOutOfRangeException("seconds");
        RequirePacedOrAuthorized(command,allowUnpaced);
        var result=new Result {
            qpc_frequency_hz=Stopwatch.IsHighResolution ? Stopwatch.Frequency : 0,
            inherited_diagnostics=InheritedDiagnostics()
        };
        var clock=Stopwatch.StartNew();
        using (var gate=new Mutex(false,RenderGateName())) {
            result.render_gate_acquired=AcquireRenderGate(gate,liveStatus,seconds,clock,result);
            result.render_gate_wait_seconds=clock.Elapsed.TotalSeconds;
            try {
                if (!result.render_gate_acquired || CancelRequested(liveStatus)) {
                    result.cancelled=CancelRequested(liveStatus);
                    result.timed_out=!result.cancelled;
                    result.child_exit_code=result.cancelled ? 125u : 124u;
                    return result;
                }
                RunChild(exe,command,cwd,log,seconds,liveStatus,result);
                return result;
            } finally {
                if (result.render_gate_acquired) gate.ReleaseMutex();
            }
        }
    }
    static void RunChild(string exe,string command,string cwd,string log,int seconds,string liveStatus,Result result) {
        string name="ArTonelico_"+Guid.NewGuid().ToString("N");
        IntPtr desktop=IntPtr.Zero,output=IntPtr.Zero,input=IntPtr.Zero,job=IntPtr.Zero;
        PI process=new PI();
        try {
            desktop=CreateDesktop(name,IntPtr.Zero,IntPtr.Zero,0,0x01ff,IntPtr.Zero);
            Require(desktop!=IntPtr.Zero,"CreateDesktopW");
            SA sa=new SA(); sa.length=Marshal.SizeOf(typeof(SA)); sa.inherit=true;
            output=CreateFile(log,0x40000000,3,ref sa,2,0x80,IntPtr.Zero);
            Require(output!=new IntPtr(-1),"open owned log");
            input=CreateFile("NUL",0x80000000,3,ref sa,3,0x80,IntPtr.Zero);
            Require(input!=new IntPtr(-1),"open NUL stdin");
            // A cancelled or crashed launcher must not leave the child
            // running after Windows releases the named mutex.
            job=CreateJobObject(IntPtr.Zero,IntPtr.Zero);
            Require(job!=IntPtr.Zero,"CreateJobObject");
            var limits=new JobLimits();
            limits.basic.flags=KillOnJobClose;
            Require(SetInformationJobObject(job,JobExtendedLimitInformation,ref limits,
                                            (uint)Marshal.SizeOf(typeof(JobLimits))),"set private child job limits");
            SI si=new SI(); si.cb=Marshal.SizeOf(typeof(SI)); si.desktop="WinSta0\\"+name;
            si.flags=0x100; si.input=input; si.output=si.error=output;
            result.qpc_create_begin=QpcSample();
            Require(CreateProcess(exe,new StringBuilder(command),IntPtr.Zero,IntPtr.Zero,true,CreateNoWindow|CreateSuspended,
                                  IntPtr.Zero,cwd,ref si,out process),"CreateProcessW");
            result.qpc_create_end=QpcSample();
            Require(AssignProcessToJobObject(job,process.process),"assign exact private child");
            Require(ResumeThread(process.thread)!=UInt32.MaxValue,"resume exact private child");
            var childClock=Stopwatch.StartNew();
            if (!String.IsNullOrEmpty(liveStatus)) {
                // One-shot identity, not HWND/focus or workload acceptance. Name
                // contains only our ASCII prefix+GUID; IDs are native integers.
                string temp=liveStatus+".new-"+Guid.NewGuid().ToString("N");
                try {
                    System.IO.File.WriteAllText(temp,"{\"pid\":"+process.pid+",\"tid\":"+process.tid+
                        ",\"desktop\":\""+name+"\",\"state\":\"launched\"}",new UTF8Encoding(false));
                    System.IO.File.Move(temp,liveStatus); // refuses an existing target
                } finally { if (System.IO.File.Exists(temp)) System.IO.File.Delete(temp); }
            }
            CloseHandle(process.thread); process.thread=IntPtr.Zero;
            bool cancelled=false;
            uint wait;
            if (String.IsNullOrEmpty(liveStatus)) wait=WaitForSingleObject(process.process,(uint)seconds*1000);
            else {
                var clock=Stopwatch.StartNew();
                do {
                    wait=WaitForSingleObject(process.process,100);
                    if (wait!=WaitTimeout) break;
                    if (CancelRequested(liveStatus)) { cancelled=true; break; }
                } while (clock.Elapsed.TotalSeconds<seconds);
            }
            bool timeout=wait==WaitTimeout;
            if (timeout) StopOwnedChild(process.process,cancelled ? 125u : 124u);
            else Require(wait==0,"wait for owned process");
            result.qpc_exit_observed=QpcSample();
            result.wall_seconds=childClock.Elapsed.TotalSeconds;
            uint code;
            Require(GetExitCodeProcess(process.process,out code),"GetExitCodeProcess");
            FT created,exited,kernel,user;
            result.cpu_times_valid=GetProcessTimes(process.process,out created,out exited,out kernel,out user);
            if (result.cpu_times_valid) {
                result.child_start_utc=DateTime.FromFileTimeUtc((long)Ticks(created)).ToString("o");
                result.child_end_utc=DateTime.FromFileTimeUtc((long)Ticks(exited)).ToString("o");
                result.cpu_seconds=(Ticks(kernel)+Ticks(user))/10000000.0;
            }
            result.pid=process.pid;
            result.child_exit_code=code;
            result.timed_out=timeout && !cancelled;
            result.cancelled=cancelled;
            result.desktop="WinSta0\\"+name;
        } finally {
            try {
                // A status-file/write/wait exception must not orphan our own child.
                if (process.process!=IntPtr.Zero && WaitForSingleObject(process.process,0)==WaitTimeout)
                    StopOwnedChild(process.process,125);
            } finally {
                if(job!=IntPtr.Zero) CloseHandle(job);
                if(process.thread!=IntPtr.Zero) CloseHandle(process.thread);
                if(process.process!=IntPtr.Zero) CloseHandle(process.process);
                if(input!=IntPtr.Zero && input!=new IntPtr(-1)) CloseHandle(input);
                if(output!=IntPtr.Zero && output!=new IntPtr(-1)) CloseHandle(output);
                if(desktop!=IntPtr.Zero) CloseDesktop(desktop);
            }
        }
    }
    static void StopOwnedChild(IntPtr process,uint code) {
        // It can exit between the timeout and this call.
        TerminateProcess(process,code);
        Require(WaitForSingleObject(process,10000)==0,"wait for owned termination");
    }
}
'@
$allowUnpaced = ($cfg.allow_unpaced -is [bool]) -and $cfg.allow_unpaced
$result = [ArTonelicoPrivateLaunch]::Run([string]$cfg.executable, [string]$cfg.command_line,
    [string]$cfg.cwd, [string]$cfg.log, [int]$cfg.timeout_seconds, [string]$cfg.live_status, $allowUnpaced)
$result | ConvertTo-Json -Compress
if ($result.timed_out -or $result.child_exit_code -ne 0) { exit 1 }
