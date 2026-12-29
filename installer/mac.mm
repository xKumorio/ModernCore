// ModernCore installer · xinitkey/ModernCore · CC BY-NC-SA 4.0
#include "messages.h"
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
void run(bool ru) {
	auto data=payload();
	validate(data);
	auto panel=[NSOpenPanel openPanel];
	panel.title=str(title);
	panel.message=ru ? @"Закройте игру и лаунчер. Выберите оболочку Sikarugir (.app) или папку с gta_sa.exe либо amazing.exe."
		: @"Close the game and launcher. Select the Sikarugir wrapper (.app) or the folder with gta_sa.exe or amazing.exe.";
	panel.prompt=ru ? @"Установить" : @"Install";
	panel.canChooseFiles=YES;
	panel.canChooseDirectories=YES;
	panel.treatsFilePackagesAsDirectories=NO;
	panel.allowedContentTypes=@[UTTypeApplicationBundle,UTTypeDirectory];
	panel.allowsMultipleSelection=NO;
	panel.canCreateDirectories=NO;
	if ([panel runModal]!=NSModalResponseOK || !panel.URL) return;
	auto game=locate(panel.URL.fileSystemRepresentation);
	checkGame();
	NSURL* base=[NSFileManager.defaultManager URLsForDirectory:NSApplicationSupportDirectory
		inDomains:NSUserDomainMask].firstObject;
	if (!base) throw Error::write;
	auto result=install(game,fs::path(base.fileSystemRepresentation)/"ModernCore/Backups",data);
	auto alert=[NSAlert new];
	alert.messageText=str(message(result.status,ru));
	auto info=[NSMutableString stringWithString:str(game.c_str())];
	if (!result.backup.empty()) {
		[info appendString:ru ? @"\n\nРезервная копия\n" : @"\n\nBackup\n"];
		[info appendString:str(result.backup.c_str())];
	}
	[info appendString:str(finish(ru))];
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
