// ModernCore installer · xinitkey/ModernCore · CC BY-NC-SA 4.0
#include "messages.h"
#include <shobjidl.h>
#include <shlobj.h>
#include <tlhelp32.h>
#include <wrl/client.h>
#include <memory>

namespace {
using namespace setup;
using Microsoft::WRL::ComPtr;
using ShellString=std::unique_ptr<wchar_t,decltype(&CoTaskMemFree)>;

std::wstring wide(const char* s) {
	int size=MultiByteToWideChar(CP_UTF8,0,s,-1,nullptr,0);
	std::wstring out(static_cast<size_t>(size),L'\0');
	if (size) {
		MultiByteToWideChar(CP_UTF8,0,s,-1,out.data(),size);
		out.pop_back();
	}
	return out;
}
std::string payload() {
	const auto res=FindResourceW(nullptr,MAKEINTRESOURCEW(101),MAKEINTRESOURCEW(10));
	if (!res) throw Error::damaged;
	const auto block=LoadResource(nullptr,res);
	const auto data=block ? LockResource(block) : nullptr;
	if (!data) throw Error::damaged;
	return std::string(static_cast<const char*>(data),SizeofResource(nullptr,res));
}
void checkGame() {
	HANDLE list=CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS,0);
	if (list==INVALID_HANDLE_VALUE) throw Error::write;
	PROCESSENTRY32W entry{};
	entry.dwSize=sizeof(entry);
	for (BOOL ok=Process32FirstW(list,&entry);ok;ok=Process32NextW(list,&entry)) {
		for (auto name:{L"gta_sa.exe",L"amazing.exe",L"Arizona Games Launcher.exe",L"Amazing Online Launcher.exe"}) {
			if (_wcsicmp(entry.szExeFile,name)==0) {
				CloseHandle(list);
				throw Error::running;
			}
		}
	}
	CloseHandle(list);
}
fs::path choose(bool ru) {
	ComPtr<IFileOpenDialog> picker;
	if (FAILED(CoCreateInstance(CLSID_FileOpenDialog,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(picker.GetAddressOf()))))
		throw Error::write;
	DWORD flags=0;
	if (FAILED(picker->GetOptions(&flags)) ||
		FAILED(picker->SetOptions(flags|FOS_PICKFOLDERS|FOS_FORCEFILESYSTEM|FOS_PATHMUSTEXIST|FOS_DONTADDTORECENT)))
		throw Error::write;
	picker->SetTitle(ru ? L"ModernCore 1.5 beta — Папка игры (gta_sa.exe или Amazing Online)"
		: L"ModernCore 1.5 beta — Game folder (gta_sa.exe or Amazing Online)");
	picker->SetOkButtonLabel(ru ? L"Установить" : L"Install");
	HRESULT result=picker->Show(nullptr);
	if (result==HRESULT_FROM_WIN32(ERROR_CANCELLED)) return {};
	ComPtr<IShellItem> item;
	PWSTR path=nullptr;
	if (FAILED(result) || FAILED(picker->GetResult(item.GetAddressOf())) ||
		FAILED(item->GetDisplayName(SIGDN_FILESYSPATH,&path))) throw Error::write;
	ShellString owned(path,&CoTaskMemFree);
	return fs::path(owned.get());
}
int run(bool ru) {
	auto data=payload();
	validate(data);
	checkGame();
	const auto selected=choose(ru);
	if (selected.empty()) return 0;
	auto game=locate(selected);
	checkGame();
	PWSTR base=nullptr;
	if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData,0,nullptr,&base))) throw Error::write;
	ShellString owned(base,&CoTaskMemFree);
	auto result=install(game,fs::path(owned.get())/"ModernCore/Backups",data);
	auto text=wide(message(result.status,ru))+L"\n"+game.wstring();
	if (!result.backup.empty())
		text+=(ru ? L"\n\nРезервная копия\n" : L"\n\nBackup\n")+result.backup.wstring();
	text+=wide(finish(ru));
	MessageBoxW(nullptr,text.c_str(),wide(title).c_str(),MB_OK|MB_ICONINFORMATION);
	return 0;
}
}
int WINAPI wWinMain(HINSTANCE,HINSTANCE,LPWSTR args,int) {
	if (wcscmp(args,L"--verify")==0) {
		try { setup::validate(payload()); return 0; } catch (...) { return 1; }
	}
	const bool ru=PRIMARYLANGID(GetUserDefaultUILanguage())==LANG_RUSSIAN;
	const HRESULT hr=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED|COINIT_DISABLE_OLE1DDE);
	auto reason=setup::Error::write;
	if (SUCCEEDED(hr)) {
		try {
			int result=run(ru);
			CoUninitialize();
			return result;
		} catch (setup::Error e) { reason=e; } catch (...) {}
		CoUninitialize();
	}
	MessageBoxW(nullptr,wide(setup::message(reason,ru)).c_str(),wide(setup::title).c_str(),MB_OK|MB_ICONERROR);
	return 1;
}
