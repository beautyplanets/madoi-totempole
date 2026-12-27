#include <windows.h>
#include <cstdio>
#include <string>
#define F(n) ((int(*)())GetProcAddress(h,n))
int main(int c,char**v){ setvbuf(stdout,0,_IONBF,0); std::string mode=v[2]; LoadLibraryA("obs-frontend-api.dll");
 HMODULE h=LoadLibraryA(v[1]); if(!h){printf("load fail %lu\n",GetLastError());return 1;}
 ((void(*)(const char*))GetProcAddress(h,"t_start"))(v[3]); printf("canInstall(no OBS window)=%d active=%d\n",F("t_can")(),F("t_active")());
 DWORD t=GetTickCount(); F("t_dl")(); if(mode=="cancel"){Sleep(150);F("t_cancel")();}
 int last=-1; while(!F("t_fin")()&&GetTickCount()-t<60000){int p=F("t_pct")(); if(p/25!=last/25||last<0){printf("%d%% ",p);last=p;} Sleep(5);}
 printf("\nfinished=%d ok=%d in %lu ms\n",F("t_fin")(),F("t_ok")(),GetTickCount()-t);
 if(F("t_ok")()){ std::wstring f=((const wchar_t*(*)())GetProcAddress(h,"t_file"))(); printf("file %ls\n",f.c_str());
  if(mode=="tamper"){FILE*o=_wfopen(f.c_str(),L"r+b");fseek(o,100000,0);fputc('X',o);fputc('Y',o);fclose(o);}
  if(mode!="nolaunch")printf("launch=%d (0 started 1 declined 2 failed)\n",F("t_launch")()); }
 F("t_stop")(); return 0; }
