// NO GAME. Actual shipped Cursor -> SDL resource -> Win32 HCURSOR dimensions/pixels.
// The private SDL_Cursor layout below is pinned to SDL 2.32.10 vendor source;
// it is read only in this diagnostic, never used by production cursor code.
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <SDL.h>
#include "at1_cursor.hpp"
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>
namespace fs=std::filesystem;
static void require(bool ok,const char *what){if(!ok)throw std::runtime_error(what);}
static HCURSOR selected_native(){
    SDL_version v{};SDL_GetVersion(&v);
    require(v.major==2&&v.minor==32&&v.patch==10,"unreviewed SDL private ABI refused");
    struct View{SDL_Cursor *next;void *driverdata;} value{};
    auto *selected=SDL_GetCursor();require(selected&&selected!=SDL_GetDefaultCursor(),"custom SDL cursor not selected");
    std::memcpy(&value,selected,sizeof value);require(value.driverdata!=nullptr,"missing native HCURSOR");
    return static_cast<HCURSOR>(value.driverdata);
}
struct NativeInfo{int w,h;unsigned x,y;};
static NativeInfo inspect(HCURSOR cursor){
    ICONINFO info{};require(GetIconInfo(cursor,&info),"GetIconInfo failed for actual SDL resource");
    BITMAP bitmap{};const bool valid=!info.fIcon&&info.hbmColor&&GetObjectW(info.hbmColor,sizeof bitmap,&bitmap);
    NativeInfo result{bitmap.bmWidth,bitmap.bmHeight,info.xHotspot,info.yHotspot};
    if(info.hbmColor)DeleteObject(info.hbmColor);if(info.hbmMask)DeleteObject(info.hbmMask);
    require(valid,"expected real color cursor, not icon/fallback");return result;
}
static void capture(HCURSOR cursor,int size,const fs::path &path,DWORD background){
    BITMAPINFO bi{};bi.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);bi.bmiHeader.biWidth=size;bi.bmiHeader.biHeight=-size;
    bi.bmiHeader.biPlanes=1;bi.bmiHeader.biBitCount=32;bi.bmiHeader.biCompression=BI_RGB;
    HDC dc=CreateCompatibleDC(nullptr);require(dc!=nullptr,"CreateCompatibleDC");void *pixels{};
    HBITMAP bitmap=CreateDIBSection(dc,&bi,DIB_RGB_COLORS,&pixels,nullptr,0);require(bitmap&&pixels,"CreateDIBSection");
    auto old=SelectObject(dc,bitmap);auto *words=static_cast<DWORD*>(pixels);
    for(int i=0;i<size*size;++i)words[i]=background;
    const bool drawn=DrawIconEx(dc,0,0,cursor,size,size,0,nullptr,DI_NORMAL)!=0;GdiFlush();
    BITMAPFILEHEADER fh{};fh.bfType=0x4d42;fh.bfOffBits=sizeof fh+sizeof bi.bmiHeader;fh.bfSize=fh.bfOffBits+DWORD(size*size*4);
    std::ofstream f(path,std::ios::binary);f.write(reinterpret_cast<char*>(&fh),sizeof fh);f.write(reinterpret_cast<char*>(&bi.bmiHeader),sizeof bi.bmiHeader);
    f.write(static_cast<char*>(pixels),size*size*4);require(bool(f),"cursor bitmap output");
    SelectObject(dc,old);DeleteObject(bitmap);DeleteDC(dc);require(drawn,"native DrawIconEx failed");
}
static int worker(const wchar_t *directory){
    const fs::path out(directory);std::string error;std::vector<std::string> rows;bool hidden_start=false,shown_mouse=false,hidden_pad=false,default_outside=false;
    try{
        wchar_t current[256]{},human[256]{};DWORD needed{};
        require(GetUserObjectInformationW(GetThreadDesktop(GetCurrentThreadId()),UOI_NAME,current,sizeof current,&needed),"worker desktop query");
        HDESK input=OpenInputDesktop(0,FALSE,DESKTOP_READOBJECTS);require(input!=nullptr,"input desktop query");
        const bool read=GetUserObjectInformationW(input,UOI_NAME,human,sizeof human,&needed)!=0;CloseDesktop(input);
        require(read&&std::wstring(current).find(L"AT1CursorResource_")==0&&std::wstring(current)!=human,"refuse user input desktop");
        SDL_SetMainReady();require(SDL_Init(SDL_INIT_VIDEO|SDL_INIT_EVENTS)==0,SDL_GetError());
        auto *window=SDL_CreateWindow("AT1 NO GAME cursor resource proof",0,0,960,540,SDL_WINDOW_HIDDEN|SDL_WINDOW_ALLOW_HIGHDPI|SDL_WINDOW_RESIZABLE);
        require(window!=nullptr,SDL_GetError());
        {
            at1_host_input::Cursor c;require(c.load((out/L"assets/cursors").string()),"production cursor resource load");
            c.update_owned(true,true,48);hidden_start=SDL_ShowCursor(SDL_QUERY)==SDL_DISABLE;require(hidden_start,"keyboard startup must hide cursor");
            SDL_Event motion{};motion.type=SDL_MOUSEMOTION;motion.motion.windowID=SDL_GetWindowID(window);motion.motion.xrel=1;
            require(SDL_PushEvent(&motion)==1,"SDL mouse queue");SDL_Event e{};
            while(SDL_PollEvent(&e))c.event(e,SDL_GetWindowID(window),true,7);
            for(int size:{32,48,64}){
                c.update_owned(true,true,size);const auto cur=selected_native();const auto info=inspect(cur);
                require(info.w==size&&info.h==size,"native kernel cursor dimensions differ from selected asset");
                require(info.x==unsigned(at1_host_input::Cursor::hotspot(size))&&info.y==info.x,"native hotspot drift");
                capture(cur,size,out/(L"native-"+std::to_wstring(size)+L"-dark.bmp"),0xff192331u);
                capture(cur,size,out/(L"native-"+std::to_wstring(size)+L"-light.bmp"),0xffe9edf2u);
            }
            for(const auto &[w,h]:{std::pair{640,480},std::pair{960,540},std::pair{1280,800},std::pair{1600,900},std::pair{1920,1080}}){
                SDL_SetWindowSize(window,w,h);SDL_PumpEvents();int aw{},ah{};SDL_GetWindowSize(window,&aw,&ah);
                const auto dpi=at1_host_input::Cursor::effective_dpi(window);const int n=at1_host_input::Cursor::window_size(window);
                if(dpi==96.0f)require(n==(ah>0&&ah<=900?48:32),"96DPI real-window low-resolution policy failed");
                c.update_owned(true,true,n);const auto info=inspect(selected_native());
                require(info.w==n&&info.h==n,"real window auto selection not consumed by native cursor");
                char row[512];std::snprintf(row,sizeof row,"{\"requested\":[%d,%d],\"actual_sdl\":[%d,%d],\"effective_dpi\":%.3f,\"logical_height\":%d,\"native_size\":[%d,%d],\"hotspot\":[%u,%u]}",w,h,aw,ah,double(dpi),int(std::lround(ah*96.0/dpi)),info.w,info.h,info.x,info.y);rows.emplace_back(row);
            }
            c.update_owned(true,true,48);shown_mouse=SDL_ShowCursor(SDL_QUERY)==SDL_ENABLE;require(shown_mouse,"mouse intent must show cursor");
            SDL_Event pad{};pad.type=SDL_CONTROLLERBUTTONDOWN;pad.cbutton.which=7;pad.cbutton.button=SDL_CONTROLLER_BUTTON_A;
            c.event(pad,SDL_GetWindowID(window),true,7);c.update_owned(true,true,48);hidden_pad=SDL_ShowCursor(SDL_QUERY)==SDL_DISABLE;require(hidden_pad,"pad must hide custom cursor");
            c.update_owned(false,false,48);default_outside=SDL_GetCursor()==SDL_GetDefaultCursor()&&SDL_ShowCursor(SDL_QUERY)==SDL_ENABLE;require(default_outside,"outside must restore default cursor");
        }
        SDL_DestroyWindow(window);SDL_Quit();
    }catch(const std::exception &e){error=e.what();SDL_Quit();}
    auto *f=_wfopen((out/L"native-cursor.json").c_str(),L"wb");if(!f)return 9;
    std::fprintf(f,"{\"status\":\"%s\",\"scope\":\"NO GAME, real SDL/Win32 color resource; controlled ownership, NOT physical input-desktop cursor capture\",\"sdl_abi\":\"2.32.10\",\"input_desktop_switched\":false,\"game_launched\":false,\"keyboard_start_hidden\":%s,\"mouse_shown\":%s,\"pad_hidden\":%s,\"outside_default\":%s,\"windows\":[",error.empty()?"passed":"failed",hidden_start?"true":"false",shown_mouse?"true":"false",hidden_pad?"true":"false",default_outside?"true":"false");
    for(std::size_t i=0;i<rows.size();++i)std::fprintf(f,"%s%s",i?",":"",rows[i].c_str());
    std::fprintf(f,"],\"error\":\"%s\"}\n",error.c_str());std::fclose(f);return error.empty()?0:1;
}
int wmain(int argc,wchar_t **argv){
    if(argc==3&&std::wstring(argv[1])==L"--worker")return worker(argv[2]);if(argc!=2)return 2;
    wchar_t self[32768]{};require(GetModuleFileNameW(nullptr,self,32768)!=0,"self path");
    const auto name=L"AT1CursorResource_"+std::to_wstring(GetCurrentProcessId());HDESK desk=CreateDesktopW(name.c_str(),nullptr,nullptr,0,GENERIC_ALL,nullptr);require(desk!=nullptr,"private desktop creation");
    std::wstring desktop=L"WinSta0\\"+name,command=L"\""+std::wstring(self)+L"\" --worker \""+argv[1]+L"\"";
    STARTUPINFOW si{};si.cb=sizeof si;si.lpDesktop=desktop.data();PROCESS_INFORMATION pi{};
    if(!CreateProcessW(self,command.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW,nullptr,nullptr,&si,&pi)){CloseDesktop(desk);return 4;}
    CloseHandle(pi.hThread);DWORD code=5;
    if(WaitForSingleObject(pi.hProcess,30000)==WAIT_OBJECT_0)GetExitCodeProcess(pi.hProcess,&code);else{TerminateProcess(pi.hProcess,5);WaitForSingleObject(pi.hProcess,3000);}
    CloseHandle(pi.hProcess);CloseDesktop(desk);return int(code);
}
