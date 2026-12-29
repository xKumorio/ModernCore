// ModernCore installer · xinitkey/ModernCore · CC BY-NC-SA 4.0
#pragma once
#include "messages.h"
#include <optional>

namespace setup {
struct Outcome { fs::path game; Result result; };
using Labels=std::vector<std::string>;

template<class UI>
int selectItem(UI& ui,const std::string& heading,const std::string& description,const Labels& labels) {
	size_t first=0;
	for (;;) {
		const auto last=std::min(first+4,labels.size());
		Labels page(labels.begin()+first,labels.begin()+last);
		if (last<labels.size()) page.push_back(ui.ru ? "Далее →" : "Next →");
		if (first) page.push_back(ui.ru ? "← Назад" : "← Previous");
		int selected=ui.ask(heading,description,page);
		if (selected<0) return -1;
		auto pos=first+static_cast<size_t>(selected);
		if (pos<last) return static_cast<int>(pos);
		if (pos==last && last<labels.size()) first=last;
		else first-=4;
	}
}

inline bool isAmazing(const fs::path& game) {
	return fs::exists(game/"amazing.exe") || fs::exists(game/"aggmain.asi") || fs::exists(game/"azmp.dll");
}
inline std::string gameName(const fs::path& game) {
	if (isAmazing(game)) return "Amazing Online";
	if (fs::exists(game/"arizona.asi") || lower(filename(game))=="arizona") return "Arizona RP";
	return "GTA San Andreas";
}
inline std::string copyLabel(const Copy& copy,bool ru) {
	auto name=filename(copy.folder);
	if (copy.legacy) return (ru ? "Старая копия · " : "Legacy · ")+name+"\n"+filename(copy.asi);
	auto date=name.substr(3,19);
	if (date.size()==19) {
		date[10]=' ';
		date[13]=date[16]=':';
	}
	return date+"\n"+filename(copy.asi);
}
inline const char* after(Status status,bool ru) {
	if (status==Status::removed) return ru ? "\n\nПри ошибке целостности проверьте файлы в лаунчере."
		: "\n\nFor integrity errors, verify game files in the launcher.";
	if (status==Status::restored) return ru ? "\n\nРезервная копия осталась на диске." : "\n\nThe backup is still available.";
	return finish(ru);
}

template<class UI>
std::optional<Outcome> manage(UI& ui,const fs::path& root,const std::string& data) {
	const bool ru=ui.ru;
	validate(data);
	for (;;) {
		auto selected=ui.choose();
		if (selected.empty()) return {};
		std::vector<fs::path> games;
		try { games=findGames(selected); }
		catch (Error e) {
			if (e!=Error::limit && e!=Error::missing) throw;
			if (ui.ask(ru?"Игра не найдена":"Game not found",message(e,ru),
					{ru?"Выбрать другую папку":"Choose another folder"})<0) return {};
			continue;
		}
		int index=0;
		if (games.size()>1) {
			Labels labels;
			for (auto& p:games) labels.push_back(gameName(p)+"\n"+utf8(p));
			index=selectItem(ui,ru?"Выберите игру":"Choose a game",utf8(selected),labels);
			if (index<0) continue;
		}
		const auto& game=games[static_cast<size_t>(index)];
		auto files=inventory(game);
		bool installed=!files.plugins.empty();
		bool current=files.plugins.size()==1 && files.plugins.front().filename()==plugin && read(game/plugin)==data;
		std::string state=installed ? (ru?"Найдена другая версия ModernCore":"Another ModernCore build detected")
			: (ru?"ModernCore не установлен":"ModernCore is not installed");
		if (current) state=ru?"Установлена версия 1.5 beta":"Version 1.5 beta is installed";
		if (files.plugins.size()>1) state=ru?"Найдено несколько копий ModernCore":"Multiple ModernCore files detected";
		auto details=utf8(game)+"\n\n"+state;
		if (isAmazing(game)) details+=ru?
			"\n\nНа одном из клиентов Amazing с этим модом не прошла проверка целостности. При такой ошибке удалите ModernCore и проверьте файлы в лаунчере."
			:"\n\nAn Amazing client reported an integrity error with this mod installed. If affected, uninstall ModernCore and verify files in the launcher.";
		details+=ru?"\n\nПеред заменой или удалением файлы будут сохранены вне игры."
			:"\n\nBefore replacing or removing files, setup backs them up outside the game.";
		Labels actions={current?(ru?"Проверить установку":"Verify installation"):
			(installed?(ru?"Обновить до 1.5 beta":"Update to 1.5 beta"):(ru?"Установить 1.5 beta":"Install 1.5 beta")),
			ru?"Откатить из копии":"Restore backup"};
		if (installed) actions.push_back(ru?"Удалить ModernCore":"Uninstall ModernCore");
		actions.push_back(ru?"Выбрать другую папку":"Change folder");
		for (;;) {
			int action=ui.ask(gameName(game),details,actions);
			if (action<0) return {};
			if (action==static_cast<int>(actions.size()-1)) break;
			if (action==1) {
				auto list=history(game,root);
				if (list.empty()) {
					ui.ask(ru?"Нет сохранённых версий":"No saved versions",
						ru?"Если это первая установка, выберите «Удалить ModernCore». Настройки сохранятся."
						:"For a first installation, choose Uninstall ModernCore. Settings will be kept.",{ru?"Назад":"Back"});
					continue;
				}
				Labels names;
				for (const auto& item:list) names.push_back(copyLabel(item,ru));
				int id=selectItem(ui,ru?"Выберите копию":"Select backup",utf8(game),names);
				if (id<0) continue;
				const auto& copy=list[static_cast<size_t>(id)];
				std::string text=utf8(copy.asi)+"\n\n→ "+utf8(game);
				if (copy.legacy) text+=ru?"\n\nУ старой копии нет привязки к игре и контрольной суммы. Восстанавливайте только свою проверенную копию."
					:"\n\nLegacy backup without a game ID or checksum. Restore only a trusted copy for this game.";
				bool ini=false;
				if (ui.ask(ru?"Восстановить эту версию?":"Restore this version?",text,
						{ru?"Восстановить":"Restore"},copy.ini.empty()?nullptr:&ini)<0) continue;
				ui.check();
				return Outcome{game,restore(game,root,copy,ini)};
			}
			if (action==2) {
				if (ui.ask(ru?"Удалить ModernCore?":"Uninstall ModernCore?",
						utf8(game)+(ru?"\n\nСохраним копию плагина. Настройки и другие моды останутся на месте."
						:"\n\nThe plugin will be backed up. Settings and other mods will stay in place."),
						{ru?"Сохранить копию и удалить":"Back up and uninstall"})<0) continue;
				ui.check();
				return Outcome{game,uninstall(game,root)};
			}
			ui.check();
			if (current) {
				validate(read(game/plugin));
				return Outcome{game,{Status::current,{}}};
			}
			return Outcome{game,install(game,root,data)};
		}
	}
}
} // namespace setup
