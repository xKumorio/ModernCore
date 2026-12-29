// ModernCore installer · xinitkey/ModernCore · CC BY-NC-SA 4.0
#include "workflow.h"
#import <AppKit/AppKit.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#include <libproc.h>

namespace {
using namespace setup;

NSString* str(const char* text) {
	return [NSString stringWithUTF8String:text];
}
void checkGame() {
	int count=proc_listallpids(nullptr,0);
	if (count<=0) throw Error::write;
	std::vector<pid_t> ids(count+128);
	count=proc_listallpids(ids.data(),static_cast<int>(ids.size()*sizeof(pid_t)));
	if (count<=0) throw Error::write;
	for (int i=0;i<count;++i) {
		char name[1024]={};
		if (proc_name(ids[i],name,sizeof(name))<=0) continue;
		auto n=lower(name);
		if (n=="gta_sa.exe" || n=="amazing.exe" || n.starts_with("arizona games l") ||
			n.starts_with("amazing online l")) throw Error::running;
	}
}
std::string payload() {
	NSURL* file=[NSBundle.mainBundle URLForResource:@"payload" withExtension:@"asi"];
	if (!file) throw Error::damaged;
	return setup::read(fs::path(file.fileSystemRepresentation));
}
struct Dialogs {
	bool ru;
	void check() { checkGame(); }
	fs::path choose() {
		auto panel=[NSOpenPanel openPanel];
		panel.title=str(title);
		panel.message=ru ? @"Выберите папку игры, лаунчера или оболочку Sikarugir (.app). Поиск пройдёт и во вложенных папках."
			: @"Select a game folder, launcher folder or Sikarugir wrapper (.app). Setup will search its subfolders.";
		panel.prompt=ru ? @"Найти игру" : @"Find game";
		panel.canChooseFiles=YES;
		panel.canChooseDirectories=YES;
		panel.treatsFilePackagesAsDirectories=NO;
		panel.allowedContentTypes=@[UTTypeApplicationBundle,UTTypeDirectory];
		panel.allowsMultipleSelection=NO;
		panel.canCreateDirectories=NO;
		if ([panel runModal]!=NSModalResponseOK || !panel.URL) return {};
		return panel.URL.fileSystemRepresentation;
	}
	int ask(const std::string& heading,const std::string& detail,const Labels& labels,bool* ini=nullptr) {
		auto alert=[NSAlert new];
		alert.messageText=str(heading.c_str());
		alert.informativeText=str(detail.c_str());
		const bool list=labels.front().find('\n')!=std::string::npos;
		NSPopUpButton* menu=nil;
		if (list) {
			menu=[[NSPopUpButton alloc] initWithFrame:NSMakeRect(0,0,460,28) pullsDown:NO];
			for (auto& label:labels) {
				auto text=[str(label.c_str()) stringByReplacingOccurrencesOfString:@"\n" withString:@" · "];
				auto item=[[NSMenuItem alloc] initWithTitle:text action:nullptr keyEquivalent:@""];
				item.toolTip=text;
				[menu.menu addItem:item];
			}
			[menu selectItemAtIndex:0];
			alert.accessoryView=menu;
			[alert addButtonWithTitle:ru?@"Выбрать":@"Select"];
		} else {
			for (auto& label:labels) [alert addButtonWithTitle:str(label.c_str())];
		}
		[alert addButtonWithTitle:ru?@"Отмена":@"Cancel"].keyEquivalent=@"\e";
		if (ini) {
			alert.showsSuppressionButton=YES;
			alert.suppressionButton.title=ru?@"Восстановить также ModernCore.ini":@"Also restore ModernCore.ini";
		}
		auto button=[alert runModal]-NSAlertFirstButtonReturn;
		if (ini) *ini=alert.suppressionButton.state==NSControlStateValueOn;
		if (list) return button==0 ? static_cast<int>(menu.indexOfSelectedItem) : -1;
		return button>=0 && static_cast<size_t>(button)<labels.size()?static_cast<int>(button):-1;
	}
};
void run(bool ru) {
	NSURL* base=[NSFileManager.defaultManager URLsForDirectory:NSApplicationSupportDirectory
		inDomains:NSUserDomainMask].firstObject;
	if (!base) throw Error::write;
	Dialogs ui{ru};
	auto outcome=manage(ui,fs::path(base.fileSystemRepresentation)/"ModernCore/Backups",payload());
	if (!outcome) return;
	const auto& result=outcome->result;
	const auto& game=outcome->game;
	auto alert=[NSAlert new];
	alert.messageText=str(message(result.status,ru));
	auto info=[NSMutableString stringWithString:str(game.c_str())];
	if (!result.backup.empty()) {
		[info appendString:ru ? @"\n\nРезервная копия\n" : @"\n\nBackup\n"];
		[info appendString:str(result.backup.c_str())];
	}
	[info appendString:str(after(result.status,ru))];
	alert.informativeText=info;
	[alert addButtonWithTitle:@"OK"];
	if (!result.backup.empty())
		[alert addButtonWithTitle:ru ? @"Показать копию" : @"Show backup"];
	if ([alert runModal]==NSAlertSecondButtonReturn)
		[NSWorkspace.sharedWorkspace openURL:[NSURL fileURLWithPath:str(result.backup.c_str())]];
}
}
int main(int argc,char** argv) {
	@autoreleasepool {
		if (argc==2 && strcmp(argv[1],"--verify")==0) {
			try { setup::validate(payload()); return 0; } catch (...) { return 1; }
		}
		auto app=[NSApplication sharedApplication];
		[app setActivationPolicy:NSApplicationActivationPolicyRegular];
		if (@available(macOS 14.0,*)) [app activate];
		else [app activateIgnoringOtherApps:YES];
		const bool ru=[NSLocale.preferredLanguages.firstObject hasPrefix:@"ru"];
		auto reason=setup::Error::write;
		try { run(ru); return 0; }
		catch (setup::Error e) { reason=e; }
		catch (...) {}
		auto alert=[NSAlert new];
		alert.alertStyle=NSAlertStyleWarning;
		alert.messageText=str(setup::title);
		alert.informativeText=str(setup::message(reason,ru));
		[alert runModal];
		return 1;
	}
}
