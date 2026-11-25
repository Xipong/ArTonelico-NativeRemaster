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
using System.Runtime.InteropServices;
using System.Text;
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
        public double wall_seconds,cpu_seconds; public bool cpu_times_valid;
    }
    [StructLayout(LayoutKind.Sequential)] struct FT { public uint low,high; }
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
    public static Result Run(string exe,string command,string cwd,string log,int seconds,string liveStatus,bool allowUnpaced) {
        if (seconds < 1 || seconds > 3600) throw new ArgumentOutOfRangeException("seconds");
        RequirePacedOrAuthorized(command,allowUnpaced);
        string name="ArTonelico_"+Guid.NewGuid().ToString("N");
        IntPtr desktop=IntPtr.Zero,output=IntPtr.Zero,input=IntPtr.Zero;
        PI process=new PI();
        try {
            desktop=CreateDesktop(name,IntPtr.Zero,IntPtr.Zero,0,0x01ff,IntPtr.Zero);
            Require(desktop!=IntPtr.Zero,"CreateDesktopW");
            SA sa=new SA(); sa.length=Marshal.SizeOf(typeof(SA)); sa.inherit=true;
            output=CreateFile(log,0x40000000,3,ref sa,2,0x80,IntPtr.Zero);
            Require(output!=new IntPtr(-1),"open owned log");
            input=CreateFile("NUL",0x80000000,3,ref sa,3,0x80,IntPtr.Zero);
            Require(input!=new IntPtr(-1),"open NUL stdin");
            SI si=new SI(); si.cb=Marshal.SizeOf(typeof(SI)); si.desktop="WinSta0\\"+name;
            si.flags=0x100; si.input=input; si.output=si.error=output;
            Require(CreateProcess(exe,new StringBuilder(command),IntPtr.Zero,IntPtr.Zero,true,0x08000000,
                                  IntPtr.Zero,cwd,ref si,out process),"CreateProcessW");
            var childClock=System.Diagnostics.Stopwatch.StartNew();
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
                var clock=System.Diagnostics.Stopwatch.StartNew();
                do {
                    wait=WaitForSingleObject(process.process,100);
                    if (wait!=258) break;
                    if (System.IO.File.Exists(liveStatus+".cancel")) { cancelled=true; break; }
                } while (clock.Elapsed.TotalSeconds<seconds);
            }
            bool timeout=wait==258;
            if (timeout) {
                Require(TerminateProcess(process.process,cancelled?125u:124u),"terminate exact owned stopped process");
                Require(WaitForSingleObject(process.process,10000)==0,"wait for owned termination");
            } else Require(wait==0,"wait for owned process");
            uint code;
            Require(GetExitCodeProcess(process.process,out code),"GetExitCodeProcess");
            FT created,exited,kernel,user;
            bool haveCpu=GetProcessTimes(process.process,out created,out exited,out kernel,out user);
            return new Result {pid=process.pid,child_exit_code=code,timed_out=timeout && !cancelled,cancelled=cancelled,desktop="WinSta0\\"+name,
                wall_seconds=childClock.Elapsed.TotalSeconds,cpu_times_valid=haveCpu,
                cpu_seconds=haveCpu?(Ticks(kernel)+Ticks(user))/10000000.0:0};
        } finally {
            // A status-file/write/wait exception must not orphan our own child.
            if(process.process!=IntPtr.Zero && WaitForSingleObject(process.process,0)==258) {
                Require(TerminateProcess(process.process,125),"terminate exact owned failed launch");
                Require(WaitForSingleObject(process.process,10000)==0,"wait for failed launch cleanup");
            }
            if(process.thread!=IntPtr.Zero) CloseHandle(process.thread);
            if(process.process!=IntPtr.Zero) CloseHandle(process.process);
            if(input!=IntPtr.Zero && input!=new IntPtr(-1)) CloseHandle(input);
            if(output!=IntPtr.Zero && output!=new IntPtr(-1)) CloseHandle(output);
            if(desktop!=IntPtr.Zero) CloseDesktop(desktop);
        }
    }
}
'@
$allowUnpaced = ($cfg.allow_unpaced -is [bool]) -and $cfg.allow_unpaced
$result = [ArTonelicoPrivateLaunch]::Run([string]$cfg.executable, [string]$cfg.command_line,
    [string]$cfg.cwd, [string]$cfg.log, [int]$cfg.timeout_seconds, [string]$cfg.live_status, $allowUnpaced)
$result | ConvertTo-Json -Compress
if ($result.timed_out -or $result.child_exit_code -ne 0) { exit 1 }
