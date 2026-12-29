// ModernCore installer · xinitkey/ModernCore · CC BY-NC-SA 4.0
#include "workflow.h"
#include <commctrl.h>
#pragma comment(lib, "comctl32.lib")
#pragma comment(linker,"/manifestdependency:\"type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")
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
fs::path chooseFolder(bool ru) {
	ComPtr<IFileOpenDialog> picker;
	if (FAILED(CoCreateInstance(CLSID_FileOpenDialog,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(picker.GetAddressOf()))))
		throw Error::write;
	DWORD flags=0;
	if (FAILED(picker->GetOptions(&flags)) ||
		FAILED(picker->SetOptions(flags|FOS_PICKFOLDERS|FOS_FORCEFILESYSTEM|FOS_PATHMUSTEXIST|FOS_DONTADDTORECENT)))
		throw Error::write;
	picker->SetTitle(ru ? L"ModernCore 1.5 beta — Выберите папку игры или лаунчера"
		: L"ModernCore 1.5 beta — Choose a game or launcher folder");
	picker->SetOkButtonLabel(ru ? L"Найти игру" : L"Find game");
	HRESULT result=picker->Show(nullptr);
	if (result==HRESULT_FROM_WIN32(ERROR_CANCELLED)) return {};
	ComPtr<IShellItem> item;
	PWSTR path=nullptr;
	if (FAILED(result) || FAILED(picker->GetResult(item.GetAddressOf())) ||
		FAILED(item->GetDisplayName(SIGDN_FILESYSPATH,&path))) throw Error::write;
	ShellString owned(path,&CoTaskMemFree);
	return fs::path(owned.get());
}
struct Dialogs {
	bool ru;
	void check() { checkGame(); }
	fs::path choose() { return chooseFolder(ru); }
	int ask(const std::string& heading,const std::string& detail,const Labels& labels,bool* ini=nullptr) {
		std::vector<std::wstring> options;
		for (auto& label:labels) {
			auto option=wide(label.c_str());
			for (size_t pos=0;(pos=option.find(L'&',pos))!=std::wstring::npos;pos+=2)
				option.insert(pos,1,L'&');
			options.push_back(option);
		}
		std::vector<TASKDIALOG_BUTTON> buttons;
		for (size_t i=0;i<options.size();++i)
			buttons.push_back({100+static_cast<int>(i),options[i].c_str()});
		auto headline=wide(heading.c_str()),body=wide(detail.c_str()),name=wide(title);
		TASKDIALOGCONFIG config{};
		config.cbSize=sizeof(config);
		config.pszWindowTitle=name.c_str();
		config.pszMainInstruction=headline.c_str();
		config.pszContent=body.c_str();
		config.dwFlags=TDF_USE_COMMAND_LINKS|TDF_ALLOW_DIALOG_CANCELLATION;
		config.dwCommonButtons=TDCBF_CANCEL_BUTTON;
		config.cButtons=static_cast<UINT>(buttons.size());
		config.pButtons=buttons.data();
		config.cxWidth=310;
		if (ini) config.pszVerificationText=ru?L"Восстановить также ModernCore.ini":L"Also restore ModernCore.ini";
		int button=0;
		BOOL restoreIni=FALSE;
		if (FAILED(TaskDialogIndirect(&config,&button,nullptr,&restoreIni))) throw Error::write;
		if (ini) *ini=restoreIni!=FALSE;
		return button>=100 && button<100+static_cast<int>(buttons.size())?button-100:-1;
	}
};
int run(bool ru) {
	PWSTR base=nullptr;
	if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData,0,nullptr,&base))) throw Error::write;
	ShellString owned(base,&CoTaskMemFree);
	Dialogs ui{ru};
	auto outcome=manage(ui,fs::path(owned.get())/"ModernCore/Backups",payload());
	if (!outcome) return 0;
	const auto& result=outcome->result;
	auto text=outcome->game.wstring();
	if (!result.backup.empty())
		text+=(ru ? L"\n\nРезервная копия\n" : L"\n\nBackup\n")+result.backup.wstring();
	text+=wide(after(result.status,ru));
	auto heading=wide(message(result.status,ru));
	if (result.backup.empty()) MessageBoxW(nullptr,text.c_str(),heading.c_str(),MB_OK|MB_ICONINFORMATION);
	else if (ui.ask(message(result.status,ru),utf8(outcome->game)+"\n\n"+utf8(result.backup)+after(result.status,ru),
			{ru?"Готово":"Done",ru?"Показать копию":"Show backup"})==1)
		ShellExecuteW(nullptr,L"open",result.backup.c_str(),nullptr,nullptr,SW_SHOWNORMAL);
	return 0;
}
}
static HRESULT CALLBACK closeTestDialog(HWND window,UINT event,WPARAM,LPARAM,LONG_PTR) {
	if (event==TDN_CREATED) PostMessageW(window,TDM_CLICK_BUTTON,IDOK,0);
	return S_OK;
}
int WINAPI wWinMain(HINSTANCE,HINSTANCE,LPWSTR args,int) {
	if (wcscmp(args,L"--test-dialog")==0) {
		TASKDIALOGCONFIG config{};
		config.cbSize=sizeof(config);
		config.pszMainInstruction=L"ModernCore Setup";
		config.dwCommonButtons=TDCBF_OK_BUTTON;
		config.pfCallback=closeTestDialog;
		int button=0;
		return SUCCEEDED(TaskDialogIndirect(&config,&button,nullptr,nullptr)) && button==IDOK ? 0 : 1;
	}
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
