// The BananaOS keyboard (banana-ui's own, in the menu's theme and language) for a game's text entry.
#pragma once
#include "lang.h"
#include "settings.h"
#include "soft.h"
#include "theme.h"

#include <cstdlib>
#include <fstream>
#include <memory>

namespace peanuts
{
	struct GameKeyboard
	{
		std::unique_ptr<banana::Settings> view;	// only while a game asks for text
		std::string assets = "/usr/share/banana/rnds", banana = "/usr/share/banana/banana", data = "/data/banana";

		static std::string setting(const std::string& file, const std::string& key, const std::string& fallback)
		{
			std::ifstream in(file);
			std::string line;
			while (std::getline(in, line))
			{
				auto eq = line.find('=');
				if (eq == std::string::npos) continue;
				auto trimmed = [](std::string s)
				{
					s.erase(0, s.find_first_not_of(" \t"));
					s.erase(s.find_last_not_of(" \t\r") + 1);
					return s;
				};
				if (trimmed(line.substr(0, eq)) == key) return trimmed(line.substr(eq + 1));
			}
			return fallback;
		}

		void open(banana::SoftBackend* backend, const std::string& title, const std::string& sub, const std::string& start,
			size_t min, size_t max)
		{
			const std::string conf = data + "/settings.conf";
			const float scale = backend->height() / 480.0f;
			const std::string language = setting(conf, "language", "en");
			if (!banana::lang::active() && banana::lang::load(assets + "/../lang", language, banana::lang::uiParts()) &&
				banana::lang::active())
			{
				rnds::setTranslator(banana::lang::tr32);
				if (auto f = rnds::Font::load(assets + "/fonts/fusion-pixel-12px-proportional-zh_hans.ttf"))
					rnds::setFallbackFont(f, 12, scale);
			}
			const std::string theme = setting(conf, "theme", "grid");
			rnds::accentTextMode = rnds::accentTextModeOf(setting(conf, "accent_text", "auto"));
			view = std::make_unique<banana::Settings>(backend, assets, data, scale, "dark");
			view->homeTheme = true;
			view->setFontDir(banana + "/fonts");
			view->setVariant(theme);
			view->openText(title, sub, start, min, max);
		}

		// true once it is done with: accepted says whether there is a text
		bool done(banana::Settings::Result result, bool& accepted, std::string& text)
		{
			if (result != banana::Settings::NAMED && result != banana::Settings::CLOSED) return false;
			accepted = result == banana::Settings::NAMED;
			text = accepted ? view->folderName : "";
			view.reset();
			return true;
		}
	};
}
