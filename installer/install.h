// ModernCore installer · xinitkey/ModernCore · CC BY-NC-SA 4.0
#pragma once
#include <ctime>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>
#include <algorithm>
#include <system_error>
#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#include <bcrypt.h>
#pragma comment(lib, "bcrypt.lib")
#else
#include <CommonCrypto/CommonDigest.h>
#include <stdio.h>
#endif

namespace setup {
namespace fs = std::filesystem;
constexpr const char* plugin = "ModernCore(tg @softik_inquisitor).asi";
constexpr const char* checksum = "75c7bf28b0d8771df27aa21e7afbc05b0ef7c24f63d07cf5bcc3a8da10d34b6e";
enum class Error { missing, ambiguous, damaged, unsafe, unknown, write, busy, rollback, running, limit, invalidBackup, changed };
enum class Status { installed, updated, current, restored, removed };
struct Result { Status status; fs::path backup; };

inline std::string unique() {
	return std::to_string(std::chrono::system_clock::now().time_since_epoch().count());
}
inline std::string lower(std::string s) {
	for (auto& c : s)
		if (c>='A' && c<='Z') c=static_cast<char>(c+('a'-'A'));
	return s;
}
inline std::string filename(const fs::path& p) {
	const auto utf=p.filename().u8string();
	return std::string(reinterpret_cast<const char*>(utf.data()),utf.size());
}
inline std::string read(const fs::path& p) {
	const auto size=fs::file_size(p);
	if (size>128*1024*1024) throw Error::unsafe;
	std::string s(static_cast<size_t>(size),'\0');
	std::ifstream in(p,std::ios::binary);
	if (!in.read(s.data(),static_cast<std::streamsize>(size)) || in.peek()!=EOF) throw Error::write;
	return s;
}
inline std::string digest(const std::string& data) {
	unsigned char hash[32]={};
#ifdef _WIN32
	BCRYPT_ALG_HANDLE alg=nullptr;
	if (BCryptOpenAlgorithmProvider(&alg,BCRYPT_SHA256_ALGORITHM,nullptr,0)<0) throw Error::damaged;
	auto hashStatus=BCryptHash(alg,nullptr,0,reinterpret_cast<PUCHAR>(const_cast<char*>(data.data())),
		static_cast<ULONG>(data.size()),hash,static_cast<ULONG>(sizeof hash));
	BCryptCloseAlgorithmProvider(alg,0);
	if (hashStatus<0) throw Error::damaged;
#else
	if (!CC_SHA256(data.data(),static_cast<CC_LONG>(data.size()),hash)) throw Error::damaged;
#endif
	const char* hex="0123456789abcdef";
	std::string result;
	for (auto b:hash) {
		result+=hex[b>>4];
		result+=hex[b&15];
	}
	return result;
}
inline void validate(const std::string& data) {
	if (data.size()!=3015680 || digest(data)!=checksum) throw Error::damaged;
}
inline bool link(const fs::path& p) {
#ifdef _WIN32
	DWORD a=GetFileAttributesW(p.c_str());
	return a!=INVALID_FILE_ATTRIBUTES && (a&FILE_ATTRIBUTE_REPARSE_POINT)!=0;
#else
	return fs::is_symlink(fs::symlink_status(p));
#endif
}
inline bool gameReady(const fs::path& folder) {
	auto present=[&](const char* name) {
		auto path=folder/name;
		std::error_code ec;
		if (!fs::is_regular_file(path,ec)) return false;
		if (link(path)) throw Error::unsafe;
		return true;
	};
	return present("gta_sa.exe") || (present("amazing.exe") && (present("azmp.dll") || present("aggmain.asi")));
}
inline std::vector<fs::path> findGames(fs::path selected) {
	if (link(selected)) throw Error::unsafe;
	const auto name=lower(filename(selected));
	if ((name=="gta_sa.exe" || name=="amazing.exe") && fs::is_regular_file(selected))
		selected=selected.parent_path();
	if (!fs::is_directory(selected)) throw Error::missing;
	selected=fs::canonical(selected);
	std::vector<fs::path> games;
	std::vector<std::pair<fs::path,int>> pending={{selected,0}};
	size_t entries=0;
	const auto until=std::chrono::steady_clock::now()+std::chrono::seconds(6);
	for (size_t i=0;i<pending.size();++i) {
		const auto [dir,depth]=pending[i];
		if (std::chrono::steady_clock::now()>until) throw Error::limit;
		if (lower(filename(dir.extension()))==".app") {
			// Only inspect the Wine drives inside application bundles.
			for (auto suffix:{"Contents/SharedSupport/prefix/drive_c","Contents/Resources/drive_c",
					"Contents/drive_c","drive_c"}) {
				auto drive=dir/suffix;
				std::error_code ec;
				if (!fs::is_directory(drive,ec)) continue;
				auto path=fs::canonical(drive);
				auto rel=path.lexically_relative(dir);
				if (rel.empty() || *rel.begin()==".." || path==dir) throw Error::unsafe;
				if (path!=drive) continue;
				pending.emplace_back(path,depth+1);
			}
			continue;
		}
		if (gameReady(dir)) {
			auto path=fs::canonical(dir);
			auto rel=path.lexically_relative(selected);
			if (rel.empty() || *rel.begin()=="..") throw Error::unsafe;
			games.push_back(path);
			// Game assets can include old clients. Never descend into a detected game.
			continue;
		}
		if (depth>=8) continue;
		std::error_code ec;
		fs::directory_iterator it(dir,fs::directory_options::skip_permission_denied,ec),end;
		for (;!ec && it!=end;it.increment(ec)) {
			if (++entries>100000 || pending.size()>5000) throw Error::limit;
			const auto& p=it->path();
			std::error_code err;
			if (!fs::is_directory(it->symlink_status(err)) || link(p)) continue;
			auto leaf=lower(filename(p));
			if (leaf.starts_with(".") || leaf.starts_with("$") || leaf=="windows" ||
				leaf=="system volume information" || leaf=="backup" || leaf=="backups" ||
				leaf=="node_modules" || leaf=="recovery" || leaf.starts_with("before-v1.5-beta-")) continue;
			pending.emplace_back(p,depth+1);
		}
	}
	if (games.empty()) throw Error::missing;
	std::sort(games.begin(),games.end());
	return games;
}
inline fs::path locate(const fs::path& selected) {
	auto games=findGames(selected);
	if (games.size()!=1) throw Error::ambiguous;
	return games.front();
}

inline bool moveNew(const fs::path& from,const fs::path& to) {
#ifdef _WIN32
	return MoveFileW(from.c_str(),to.c_str())!=0;
#else
	return renamex_np(from.c_str(),to.c_str(),RENAME_EXCL)==0;
#endif
}
inline void copyChecked(const fs::path& src,const fs::path& dest) {
	if (!fs::copy_file(src,dest) || read(src)!=read(dest)) throw Error::write;
}
struct Files {
	std::vector<fs::path> plugins;
	fs::path ini;
};
inline Files inventory(const fs::path& game) {
	Files files;
	for (const auto& entry:fs::directory_iterator(game)) {
		auto p=entry.path();
		auto name=lower(filename(p));
		if (name!="moderncore.ini" && !(name.starts_with("moderncore") && name.ends_with(".asi"))) continue;
		if (link(p) || !fs::is_regular_file(p) || fs::hard_link_count(p)>1) throw Error::unsafe;
		if (name=="moderncore.ini") {
			if (!files.ini.empty()) throw Error::unsafe;
			files.ini=p;
		} else if (name=="moderncore.asi" || name==lower(plugin)) files.plugins.push_back(p);
		else throw Error::unknown;
	}
	std::sort(files.plugins.begin(),files.plugins.end());
	return files;
}
inline std::string utf8(const fs::path& p) {
	auto s=p.u8string();
	return std::string(reinterpret_cast<const char*>(s.data()),s.size());
}
inline std::string gameID(const fs::path& game) {
	return digest(utf8(fs::canonical(game)))+"\n";
}
inline std::string metadata(const fs::path& game,const Files& files) {
	auto s=gameID(game);
	for (auto& p:files.plugins) s+=filename(p)+" "+digest(read(p))+"\n";
	if (!files.ini.empty()) s+=filename(files.ini)+" "+digest(read(files.ini))+"\n";
	return s;
}
inline void writeChecked(const fs::path& path,const std::string& data) {
	std::ofstream out(path,std::ios::binary);
	out.write(data.data(),static_cast<std::streamsize>(data.size()));
	out.close();
	if (!out || read(path)!=data) throw Error::write;
}
inline std::string backupName() {
	auto now=std::time(nullptr);
	std::tm local{};
#ifdef _WIN32
	if (localtime_s(&local,&now)) throw Error::write;
#else
	if (!localtime_r(&now,&local)) throw Error::write;
#endif
	char stamp[32]={};
	if (!std::strftime(stamp,sizeof stamp,"%Y-%m-%d_%H.%M.%S",&local)) throw Error::write;
	return std::string("MC-")+stamp+"-"+unique();
}
inline fs::path save(const fs::path& game,const Files& files,const fs::path& root) {
	if (files.plugins.empty() && files.ini.empty()) return {};
	auto rel=fs::weakly_canonical(root).lexically_relative(fs::canonical(game));
	if ((!rel.empty() && *rel.begin()!="..") || link(root)) throw Error::unsafe;
	fs::create_directories(root);
	auto folder=root/backupName();
	if (!fs::create_directory(folder)) throw Error::write;
	for (auto& p:files.plugins) copyChecked(p,folder/p.filename());
	if (!files.ini.empty()) copyChecked(files.ini,folder/files.ini.filename());
	writeChecked(folder/"manifest.txt",metadata(game,inventory(folder)));
	return folder;
}
struct Copy {
	fs::path folder,asi,ini;
	bool legacy;
};
inline std::vector<Copy> history(const fs::path& game,const fs::path& root) {
	std::vector<Copy> list;
	if (!fs::is_directory(root) || link(root)) return list;
	auto id=gameID(game);
	for (const auto& item:fs::directory_iterator(root)) {
		try {
			auto p=item.path();
			auto name=filename(p);
			bool legacy=name.starts_with("before-v1.5-beta-");
			if ((!legacy && !name.starts_with("MC-")) || link(p) || !item.is_directory()) continue;
			auto manifest=p/"manifest.txt";
			if (!legacy && (link(manifest) || !fs::is_regular_file(manifest) ||
				fs::file_size(manifest)>4096 || !read(manifest).starts_with(id))) continue;
			auto files=inventory(p);
			for (auto& asi:files.plugins) list.push_back({p,asi,files.ini,legacy});
		} catch (Error) { continue; }
		catch (const fs::filesystem_error&) { continue; }
	}
	std::sort(list.begin(),list.end(),[](const Copy& a,const Copy& b) {
		if (a.legacy!=b.legacy) return !a.legacy;
		return a.asi>b.asi;
	});
	return list;
}
struct Change {
	fs::path name;
	std::string data;
};

// Stage both files before moving any originals. Never overwrite a file created concurrently.
inline Result commit(const fs::path& game,const fs::path& root,Status status,
	const std::vector<Change>& changes,bool replaceIni,bool failCommit=false) {
	if (link(game) || !gameReady(game)) throw Error::missing;
	auto files=inventory(game);
	if (status==Status::removed && files.plugins.empty()) throw Error::changed;
	auto originals=files.plugins;
	if (replaceIni && !files.ini.empty()) originals.push_back(files.ini);
	const auto work=game/".moderncore-install";
	if (!fs::create_directory(work)) throw Error::busy;
	fs::path backup;
	size_t moved=0,placed=0;
	std::error_code ec;
	auto stage=[&](size_t i){return work/("stage"+std::to_string(i)+".tmp");};
	try {
		for (size_t i=0;i<changes.size();++i) writeChecked(stage(i),changes[i].data);
		backup=save(game,files,root);
		for (auto& p:originals) {
			if (read(p)!=read(backup/p.filename()) || !moveNew(p,work/p.filename())) throw Error::write;
			++moved;
		}
		for (auto& change:changes) {
			auto target=game/change.name;
			if (!moveNew(stage(placed),target)) throw Error::write;
			++placed;
			if (read(target)!=change.data || failCommit) throw Error::write;
		}
	} catch (...) {
		bool restored=true;
		while (placed) {
			--placed;
			if (!moveNew(game/changes[placed].name,stage(placed))) restored=false;
		}
		while (moved) {
			const auto& p=originals[--moved];
			if (!moveNew(work/p.filename(),p)) restored=false;
		}
		if (!restored) throw Error::rollback;
		for (size_t i=0;i<changes.size();++i) fs::remove(stage(i),ec);
		fs::remove(work,ec);
		throw;
	}
	for (auto& p:originals) fs::remove(work/p.filename(),ec);
	fs::remove(work,ec);
	return {status,backup};
}
inline Result install(const fs::path& game,const fs::path& root,const std::string& data,bool failCommit=false) {
	validate(data);
	if (!gameReady(game)) throw Error::missing;
	auto files=inventory(game);
	if (files.plugins.size()==1 && files.plugins.front().filename()==plugin && read(game/plugin)==data)
		return {Status::current,{}};
	return commit(game,root,files.plugins.empty()?Status::installed:Status::updated,{{plugin,data}},false,failCommit);
}
inline Result uninstall(const fs::path& game,const fs::path& root) {
	return commit(game,root,Status::removed,{},false);
}
inline Result restore(const fs::path& game,const fs::path& root,const Copy& copy,bool ini,bool failCommit=false) {
	auto choices=history(game,root);
	if (std::none_of(choices.begin(),choices.end(),[&](const Copy& c) {
		return c.folder==copy.folder && c.asi==copy.asi && c.ini==copy.ini && c.legacy==copy.legacy;
	})) throw Error::invalidBackup;
	auto data=read(copy.asi);
	if (data.empty()) throw Error::invalidBackup;
	std::vector<Change> changes={{copy.asi.filename(),data}};
	if (ini && !copy.ini.empty()) changes.push_back({"ModernCore.ini",read(copy.ini)});
	if (!copy.legacy) {
		auto expected=read(copy.folder/"manifest.txt");
		if (expected!=metadata(game,inventory(copy.folder))) throw Error::invalidBackup;
		for (auto& change:changes)
			if (expected.find(" "+digest(change.data)+"\n")==std::string::npos) throw Error::invalidBackup;
	}
	return commit(game,root,Status::restored,changes,changes.size()==2,failCommit);
}
} // namespace setup
