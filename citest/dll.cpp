#include "../src/obs/UpdateCheck.h"
#include <obs-module.h>
#define X extern "C" __declspec(dllexport)
static std::shared_ptr<updatecheck::Download> d;
X void t_start(const char* c){ updatecheck::start(c);} X void t_stop(){updatecheck::stop();}
X int t_can(){return updatecheck::canInstall();} X int t_active(){return updatecheck::outputsActive();}
X void t_dl(){d=updatecheck::startDownload();} X int t_pct(){return d->percent;} X int t_fin(){return d->finished;} X int t_ok(){return d->ok;}
X void t_cancel(){d->cancelled=true;} X const wchar_t* t_file(){return d->file.c_str();} X int t_launch(){return (int)updatecheck::launchInstaller(*d);}
