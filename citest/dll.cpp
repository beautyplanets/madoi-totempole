#include "../src/obs/UpdateCheck.h"
#include <obs-module.h>
#include <string>
#define X extern "C" __declspec(dllexport)
X void t_start(const char* d){ updatecheck::start(d);} X void t_stop(){updatecheck::stop();}
X void t_set(int v){updatecheck::setEnabled(v!=0);} X int t_enabled(){return updatecheck::enabled();}
X const char* t_new(){ static std::string s; s=updatecheck::newerVersion(); return s.c_str(); }
