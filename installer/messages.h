// ModernCore installer · xinitkey/ModernCore · CC BY-NC-SA 4.0
#pragma once
#include "install.h"

namespace setup {
constexpr auto title="ModernCore 1.5 beta";
inline const char* message(Error error,bool ru) {
	switch (error) {
	case Error::limit:
		return ru ? "Слишком много папок. Выберите папку ближе к игре." : "Search limit reached. Choose a folder closer to the game.";
	case Error::invalidBackup:
		return ru ? "Копия повреждена или не подходит для этой игры." : "The backup is damaged or does not match this game.";
	case Error::changed:
		return ru ? "Файлы игры изменились. Повторите поиск." : "Game files changed. Search again.";
	case Error::missing:
		return ru ? "Выберите папку с gta_sa.exe или с amazing.exe и файлом azmp.dll либо aggmain.asi."
			: "Choose the folder containing gta_sa.exe or amazing.exe with azmp.dll or aggmain.asi.";
	case Error::ambiguous:
		return ru ? "Нашлось несколько игр. Выберите папку нужной игры."
			: "Multiple games found. Select the specific game folder.";
	case Error::damaged:
		return ru ? "Проверка ModernCore не прошла. Загрузите установщик заново из релиза."
			: "ModernCore failed verification. Download the installer again from the release.";
	case Error::unsafe:
		return ru ? "Проверьте ссылки и типы файлов в папке игры. Можно выполнить установку вручную."
			: "Check for links or unexpected file types in the game folder. You can install manually.";
	case Error::unknown:
		return ru ? "В папке есть ASI с нестандартным именем ModernCore. Перенесите его за пределы игры и повторите установку."
			: "Move the custom-named ModernCore ASI out of the game folder and retry.";
	case Error::busy:
		return ru ? "Папка .moderncore-install уже существует. Проверьте, завершена ли предыдущая установка, и сохраните содержимое папки."
			: ".moderncore-install already exists. Check the previous installation and save the folder contents.";
	case Error::rollback:
		return ru ? "Не удалось вернуть исходные файлы. До запуска игры проверьте .moderncore-install и резервные копии."
			: "Could not restore all files. Check .moderncore-install and backups before running the game.";
	case Error::running:
		return ru ? "Сначала закройте игру и лаунчер, затем запустите установщик ещё раз."
			: "Close the game and launcher, then run setup again.";
	default:
		return ru ? "Не удалось установить мод. Закройте игру и лаунчер, проверьте права записи и свободное место."
			: "Installation failed. Close the game and launcher, check write access and free space.";
	}
}
inline const char* message(Status status,bool ru) {
	if (status==Status::removed) return ru ? "ModernCore удалён. Настройки сохранены." : "ModernCore removed. Settings preserved.";
	if (status==Status::restored) return ru ? "Версия из резервной копии восстановлена." : "Backup restored.";
	if (status==Status::current) return ru ? "Эта версия уже установлена." : "This version is already installed.";
	if (status==Status::updated) return ru ? "ModernCore обновлён." : "ModernCore updated.";
	return ru ? "ModernCore установлен." : "ModernCore installed.";
}
inline const char* finish(bool ru) {
	return ru ? "\n\nДля запуска нужны загрузчик ASI и Direct3D 11. Меню открывается клавишей F12."
		: "\n\nRequires an ASI loader and Direct3D 11. Press F12 in game for settings.";
}
}
