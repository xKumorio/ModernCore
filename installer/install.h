// ModernCore installer · xinitkey/ModernCore · CC BY-NC-SA 4.0
#pragma once
#include <array>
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
enum class Error { missing, ambiguous, damaged, unsafe, unknown, write, busy, rollback, running };
enum class Status { installed, updated, current };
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
inline void validate(const std::string& data) {
	if (data.size()!=3015680) throw Error::damaged;
	unsigned char hash[32]={};
#ifdef _WIN32
	BCRYPT_ALG_HANDLE alg=nullptr;
	if (BCryptOpenAlgorithmProvider(&alg,BCRYPT_SHA256_ALGORITHM,nullptr,0)<0) throw Error::damaged;
	auto result=BCryptHash(alg,nullptr,0,reinterpret_cast<PUCHAR>(const_cast<char*>(data.data())),
		static_cast<ULONG>(data.size()),hash,static_cast<ULONG>(sizeof hash));
	BCryptCloseAlgorithmProvider(alg,0);
	if (result<0) throw Error::damaged;
#else
	if (!CC_SHA256(data.data(),static_cast<CC_LONG>(data.size()),hash)) throw Error::damaged;
#endif
	const char* hex="0123456789abcdef";
	for (size_t i=0;i<sizeof hash;++i)
		if (hex[hash[i]>>4]!=checksum[2*i] || hex[hash[i]&15]!=checksum[2*i+1]) throw Error::damaged;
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
inline fs::path locate(fs::path selected) {
	const auto name=lower(filename(selected));
	if ((name=="gta_sa.exe" || name=="amazing.exe") && fs::is_regular_file(selected))
		selected=selected.parent_path();
	if (!fs::is_directory(selected)) throw Error::missing;
	selected=fs::canonical(selected);
	std::vector<fs::path> games;
	std::vector<fs::path> roots={selected};
	if (lower(filename(selected.extension()))==".app") {
		roots={selected/"Contents/SharedSupport/prefix/drive_c",selected/"Contents/Resources/drive_c",
			selected/"Contents/drive_c",selected/"drive_c"};
	}
	for (auto& root:roots) {
		for (const auto& suffix:{"","Amazing Online","Program Files/Amazing Online","Program Files (x86)/Amazing Online",
			"bin/arizona","arizona","Arizona Games Launcher/bin/arizona",
			"Program Files/Arizona Games Launcher/bin/arizona","Program Files (x86)/Arizona Games Launcher/bin/arizona"}) {
			auto candidate=root/suffix;
			if (!gameReady(candidate)) continue;
			auto path=fs::canonical(candidate);
			auto relative=path.lexically_relative(selected);
			if (relative.empty() || *relative.begin()=="..") throw Error::unsafe;
			if (std::none_of(games.begin(),games.end(),[&](auto& other){return fs::equivalent(path,other);}))
				games.push_back(path);
		}
	}
	if (games.empty()) throw Error::missing;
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
inline Result install(const fs::path& game,const fs::path& backupRoot,const std::string& data
#ifdef MC_INSTALLER_TEST
	,bool failCommit=false
#endif
) {
	validate(data);
	if (!gameReady(game)) throw Error::missing;
	const auto target=game/plugin;
	std::vector<fs::path> old;
	fs::path ini;
	for (const auto& entry:fs::directory_iterator(game)) {
		auto p=entry.path();
		auto name=lower(filename(p));
		if (name!="moderncore.ini" && !(name.starts_with("moderncore") && name.ends_with(".asi"))) continue;
		if (link(p) || !fs::is_regular_file(p) || fs::hard_link_count(p)>1) throw Error::unsafe;
		if (name=="moderncore.ini") ini=p;
		else if (name=="moderncore.asi" || name==lower(plugin)) old.push_back(p);
		else throw Error::unknown;
	}
	if (old.size()==1 && old[0].filename()==target.filename() && read(target)==data)
		return {Status::current,{}};

	const auto work=game/".moderncore-install";
	if (!fs::create_directory(work)) throw Error::busy;
	const auto staged=work/"payload.tmp";
	fs::path backup;
	size_t moved=0;
	bool placed=false;
	std::error_code ec;
	try {
		{
			std::ofstream out(staged,std::ios::binary);
			out.write(data.data(),static_cast<std::streamsize>(data.size()));
			out.close();
			if (!out) throw Error::write;
		}
		validate(read(staged));
		if (!old.empty() || !ini.empty()) {
			fs::create_directories(backupRoot);
			auto rel=fs::canonical(backupRoot).lexically_relative(fs::canonical(game));
			if (!rel.empty() && *rel.begin()!="..") throw Error::unsafe;
			backup=backupRoot/("before-v1.5-beta-"+unique());
			if (!fs::create_directory(backup)) throw Error::write;
			for (auto& p:old) copyChecked(p,backup/p.filename());
			if (!ini.empty()) copyChecked(ini,backup/ini.filename());
		}
		// Keep the originals on this volume until the installed bytes have been checked.
		for (auto& p:old) {
			if (read(p)!=read(backup/p.filename()) || !moveNew(p,work/p.filename())) throw Error::write;
			++moved;
		}
#ifdef MC_INSTALLER_TEST
		if (failCommit) throw Error::write;
#endif
		if (!moveNew(staged,target)) throw Error::write;
		placed=true;
		validate(read(target));
	} catch (...) {
		bool restored=true;
		if (placed && !moveNew(target,staged)) restored=false;
		while (moved) {
			const auto& p=old[--moved];
			if (!moveNew(work/p.filename(),p)) restored=false;
		}
		if (!restored) throw Error::rollback;
		fs::remove(staged,ec);
		fs::remove(work,ec);
		throw;
	}
	for (auto& p:old) fs::remove(work/p.filename(),ec);
	fs::remove(work,ec);
	return {old.empty()?Status::installed:Status::updated,backup};
}
} // namespace setup
