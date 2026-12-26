#include <windows.h>
#include <cstdio>
#include <chrono>
#include <string>
double now(){return std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();}
int main(int c,char**v){ setvbuf(stdout,0,_IONBF,0);
 std::string mode=v[2]; HMODULE h=LoadLibraryA(v[1]); if(!h){printf("load fail %lu\n",GetLastError());return 1;}
 auto st=(void(*)(const char*))GetProcAddress(h,"t_start"); auto sp=(void(*)())GetProcAddress(h,"t_stop");
 auto nw=(const char*(*)())GetProcAddress(h,"t_new"); auto se=(void(*)(int))GetProcAddress(h,"t_set");
 double t=now(); st(v[3]); printf("start %.2f ms\n",now()-t);
 if(mode=="quick"){ Sleep(300); t=now(); sp(); FreeLibrary(h); printf("stop+free %.2f ms, loaded right after: %d\n",now()-t,GetModuleHandleA(v[1])!=0);
   for(int i=0;i<60&&GetModuleHandleA(v[1]);++i)Sleep(1000); printf("loaded at end: %d (%.0f ms)\n",GetModuleHandleA(v[1])!=0,now()-t); return 0;}
 if(mode=="exit"){ Sleep(300); t=now(); sp(); FreeLibrary(h); printf("stop %.2f ms\n",now()-t); return 0;}
 if(mode=="off"){ se(0); Sleep(3000); printf("off new=[%s]\n",nw()); sp(); return 0;}
 Sleep(atoi(v[4])); printf("new=[%s]\n",nw()); sp(); return 0; }
