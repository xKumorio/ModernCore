// ModernCore installer · xinitkey/ModernCore · CC BY-NC-SA 4.0
#include "install.h"
#include <cassert>
#include <iostream>
using namespace setup;
static void put(const fs::path& p, const std::string& s) {
	fs::create_directories(p.parent_path());
	std::ofstream out(p,std::ios::binary);
	out << s;
	assert(out.good());
}
template<class F> void fails(Error expected, F f) {
	try { f(); } catch (Error e) { assert(e==expected); return; }
	assert(false);
}
int main(int argc,char** argv) {
	assert(argc==2);
	auto payload=read(fs::path(argv[1]));
	auto root=fs::temp_directory_path()/("ModernCoreTest-"+unique());
	assert(fs::create_directory(root));
	auto backup=root/"backups";
	auto wrapper=root/u8"Аризона 10.app";
	auto c=wrapper/"Contents/SharedSupport/prefix/drive_c";
	auto launcher=c/"Program Files/Arizona Games Launcher";
	auto game=launcher/"bin/arizona";
	auto exe=game/"gta_sa.exe";
	auto ini=game/"ModernCore.ini";
	auto file=game/plugin;
	auto legacy=game/"ModernCore.asi";
	fails(Error::missing,[&]{ locate(root); });
	put(exe,"MZtest");
	for(const auto& path:{wrapper,c,launcher,launcher/"bin",game,exe})
		assert(fs::equivalent(locate(path),game));
	auto amazing=c/"Program Files/Amazing Online";
	put(amazing/"amazing.exe","MZ");
	fails(Error::missing,[&]{ locate(amazing); });
	put(amazing/"azmp.dll","marker");
	assert(fs::equivalent(locate(amazing),amazing));
	auto installed=install(amazing,backup,payload);
	assert(installed.status==Status::installed && read(amazing/plugin)==payload);
	fs::rename(amazing/"azmp.dll",amazing/"aggmain.asi");
	assert(fs::equivalent(locate(amazing/"amazing.exe"),amazing));
	fails(Error::ambiguous,[&]{ locate(wrapper); });
	fs::remove(amazing/"amazing.exe");
	auto second=c/"Program Files (x86)/Arizona Games Launcher/bin/arizona/gta_sa.exe";
	put(second,"MZ");
	fails(Error::ambiguous,[&]{ locate(wrapper); });
	fs::remove(second);
	auto bad=payload;
	bad[0]^=1;
	fails(Error::damaged,[&]{ install(game,backup,bad); });
	assert(!fs::exists(file));
	assert(install(game,backup,payload).status==Status::installed);
	assert(read(file)==payload && !fs::exists(ini));
	assert(install(game,backup,payload).status==Status::current);
	put(ini,"MaxFps=75\r\n"); put(file,"old"); put(legacy,"legacy");
	put(game/"Other.asi","other"); put(game/"ModernCore.ini.bak","ignore");
	auto upgraded=install(game,backup,payload);
	assert(upgraded.status==Status::updated && !fs::exists(legacy));
	assert(read(upgraded.backup/plugin)=="old");
	assert(read(upgraded.backup/legacy.filename())=="legacy");
	assert(read(upgraded.backup/ini.filename())==read(ini));
	assert(read(file)==payload && read(ini)=="MaxFps=75\r\n");
	assert(read(game/"Other.asi")=="other" && read(game/"ModernCore.ini.bak")=="ignore");
	put(legacy,"dup");
	auto before=read(file);
	fails(Error::write,[&]{ install(game,backup,payload,true); });
	assert(read(file)==before && read(legacy)=="dup" && read(ini)=="MaxFps=75\r\n");
	assert(install(game,backup,payload).status==Status::updated);
	assert(!fs::exists(legacy));
	put(game/"ModernCore-custom.asi","unknown");
	fails(Error::unknown,[&]{ install(game,backup,payload); });
	assert(read(game/"ModernCore-custom.asi")=="unknown");
	fs::remove(game/"ModernCore-custom.asi");
	fs::remove(file);
	fs::create_directory(file);
	fails(Error::unsafe,[&]{ install(game,backup,payload); });
	fs::remove(file);
#ifndef _WIN32
	fs::create_symlink(ini,file);
	fails(Error::unsafe,[&]{ install(game,backup,payload); });
	assert(read(ini)=="MaxFps=75\r\n");
	fs::remove(file);
	fs::create_directories(root/"fake.app");
	fs::create_directory_symlink(c,root/"fake.app/drive_c");
	fails(Error::unsafe,[&]{ locate(root/"fake.app"); });
#endif
	fs::remove_all(root);
	std::cout<<"PASS: paths, ambiguity, integrity, first install, update, INI, backup, repeated install, duplicates, rollback and unsafe targets\n";
}
