#include <windows.h>
#include <cstdio>
int main(int c,char**){ char d[999]; GetCurrentDirectoryA(999,d); char e[999]; GetModuleFileNameA(0,e,999); strcat(e,".txt"); FILE*f=fopen(e,"w"); fprintf(f,"cwd=%s argc=%d",d,c); fclose(f);} 
