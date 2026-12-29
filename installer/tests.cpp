// ModernCore installer · xinitkey/ModernCore · CC BY-NC-SA 4.0
#include "workflow.h"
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
struct Script {
	bool ru=true;
	fs::path dir;
	std::vector<int> clicks;
	size_t pos=0;
	bool checked=false;
	fs::path choose() const { return dir; }
	void check() { checked=true; }
	int ask(const std::string&,const std::string&,const Labels& options,bool* ini=nullptr) {
		assert(pos<clicks.size());
		if (ini) *ini=true;
		int n=clicks[pos++];
		assert(n<static_cast<int>(options.size()));
		return n;
	}
};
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
	auto library=root/u8"Мои игры";
	auto pc=library/"Amazing Games/Amazing Online/PC";
	put(pc/"amazing.exe","MZ"); put(pc/"aggmain.asi","marker");
	assert(fs::equivalent(locate(library),pc));
	assert(fs::equivalent(locate(pc.parent_path()),pc));
	assert(fs::equivalent(locate(pc),pc));
	put(library/"backup/gta_sa.exe","MZ");
	assert(fs::equivalent(locate(library),pc));
	put(library/"GTA/San Andreas/gta_sa.exe","MZ");
	fails(Error::ambiguous,[&]{ locate(library); });
	assert(findGames(library).size()==2);
#ifndef _WIN32
	fs::create_directory_symlink(game,library/"shortcut");
	assert(findGames(library).size()==2);
#endif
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
	auto undo=root/"Restore";
	put(undo/"gta_sa.exe","MZ");
	put(undo/"ModernCore.asi","previous");
	put(undo/"ModernCore.ini","original");
	auto saved=install(undo,backup,payload);
	auto choices=history(undo,backup);
	assert(choices.size()==1 && choices.front().folder==saved.backup);
	auto copy=choices.front();
	assert(history(pc,backup).empty());
	put(undo/"ModernCore.ini","changed");
	fails(Error::invalidBackup,[&]{ restore(pc,backup,copy,false); });
	fails(Error::write,[&]{ restore(undo,backup,copy,true,true); });
	assert(read(undo/plugin)==payload && read(undo/"ModernCore.ini")=="changed");
	auto restored=restore(undo,backup,copy,true);
	assert(restored.status==Status::restored && read(restored.backup/plugin)==payload);
	assert(!fs::exists(undo/plugin) && read(undo/"ModernCore.asi")=="previous");
	assert(read(undo/"ModernCore.ini")=="original");
	auto removed=uninstall(undo,backup);
	assert(!fs::exists(undo/"ModernCore.asi") && read(removed.backup/"ModernCore.asi")=="previous");
	assert(read(undo/"ModernCore.ini")=="original");
	put(undo/"ModernCore.ini","custom");
	restore(undo,backup,copy,false);
	assert(read(undo/"ModernCore.ini")=="custom");
	put(copy.folder/"ModernCore.asi","corrupted");
	fails(Error::invalidBackup,[&]{ restore(undo,backup,copy,false); });
	assert(read(undo/"ModernCore.asi")=="previous");
	auto oldBackup=backup/"before-v1.5-beta-123";
	put(oldBackup/plugin,"original installer");
	auto older=history(undo,backup);
	assert(older.back().legacy && older.back().folder==oldBackup);
	restore(undo,backup,older.back(),false);
	assert(read(undo/plugin)=="original installer" && !fs::exists(undo/"ModernCore.asi"));
	auto gui=root/"user/Games";
	auto first=gui/"Amazing Games/Amazing Online/PC";
	put(first/"amazing.exe","MZ"); put(first/"azmp.dll","marker");
	put(gui/"GTA/gta_sa.exe","MZ");
	auto store=root/"other";
	Script cancel{true,gui,{0,-1}};
	assert(!manage(cancel,store,payload) && !cancel.checked && !fs::exists(first/plugin));
	Script add{true,gui,{0,0}};
	assert(manage(add,store,payload)->result.status==Status::installed && add.checked);
	assert(!fs::exists(gui/"GTA"/plugin));
	Script verify{false,first,{0}};
	assert(manage(verify,store,payload)->result.status==Status::current);
	Script keep{true,first,{2,-1,-1}};
	assert(!manage(keep,store,payload) && !keep.checked && fs::exists(first/plugin));
	Script remove{true,first,{2,0}};
	assert(manage(remove,store,payload)->result.status==Status::removed && !fs::exists(first/plugin));
	Script back{false,first,{1,0,0}};
	assert(manage(back,store,payload)->result.status==Status::restored && read(first/plugin)==payload);
	Script pages{true,first,{4,1,4,0}};
	assert(selectItem(pages,"","",{"a","b","c","d","e"})==4);
	fs::remove_all(root);
	std::cout<<"PASS: setup menu, recursive search, multiple games, cancel, uninstall, restore, legacy, tampering, paths, ambiguity, integrity, first install, update, INI, backup, repeated install, duplicates, rollback and unsafe targets\n";
}
