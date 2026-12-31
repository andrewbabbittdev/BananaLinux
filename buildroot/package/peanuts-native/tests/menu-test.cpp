// SPDX-License-Identifier: GPL-3.0-or-later
#define main peanuts_command_main
#include "../peanuts-ui.cpp"
#undef main
#include <cassert>

struct AppTest
{
	static void press(App& app, Key key)
	{
		InputEvent event{}; event.type = InputEvent::PRESS; event.key = key;
		app.event(event);
	}

	static void letGo(App& app, Key key)
	{
		InputEvent event{}; event.type = InputEvent::RELEASE; event.key = key;
		app.event(event);
	}

	static void run(App& app)
	{
		assert(app.option("companion", "on") == "on");
		app.games = { app.data.parent_path() / "Game = One.NUP" };
		app.playing = true;
		// F alone opens the menu when let go; while held the game gets no buttons.
		press(app, Key::MENU);
		assert(!app.menu && pn_load(&app.shared->capture) == 1);
		letGo(app, Key::MENU);
		assert(app.menu && pn_load(&app.shared->capture) == 1);
		assert(pn_load(&app.shared->menu_open) == 1 && pn_load(&app.shared->menu_request) == 1);
		app.dirty = false;
		pn_store(&app.shared->menu_response, 1);
		app.updateShared();
		assert(app.dirty && app.seenMenu == 1);
		app.render();
		app.setMenu(true);
		assert(!app.menuReady());
		app.menuAsked -= std::chrono::seconds(4);
		assert(app.menuReady());
		app.setMenu(false);
		assert(!app.menu && pn_load(&app.shared->capture) == 0);
		assert(pn_load(&app.shared->menu_open) == 0 && pn_load(&app.shared->menu_request) == 3);

		// Back from a sleep the game goes on, unless the player asked for the menu.
		app.resume();
		assert(!app.menu);
		std::ofstream(app.settingsDir() / "peanuts.conf") << "peanuts_pause = on\n";
		app.resume();
		assert(app.menu);
		app.setMenu(false);

		fs::path settings = app.settingsDir();
		std::ofstream(settings / "peanuts.conf") << "peanuts_fps = 30\n";
		std::ofstream(settings / "switch-per-game-fps.conf")
			<< "# Keep this comment\nswitch/Other.nup = 60\nswitch/Game = One.NUP = 30\n";
		assert(app.option("fps", "profile") == "30");
		app.changeOption(4, 2);
		assert(app.option("fps", "profile") == "60");
		std::ifstream file(settings / "switch-per-game-fps.conf");
		std::string contents((std::istreambuf_iterator<char>(file)), {});
		assert(contents == "# Keep this comment\nswitch/Other.nup = 60\nswitch/Game = One.NUP = 60\n");
		InputEvent touch{}; touch.type = InputEvent::TOUCH_DOWN; touch.screen = 1;
		touch.x = 48; touch.y = 245;
		app.menuInput(touch);
		assert(app.menuEvents.front().kind == BM_EV_TOUCH && app.menuEvents.front().x == 48);
		InputEvent release{}; release.type = InputEvent::RELEASE; release.key = Key::RIGHT;
		app.menuInput(release);
		assert(app.menuEvents.back().key == BM_RIGHT && !app.menuEvents.back().down);
		int16_t clip[] = { -32768, 32767 };
		app.loadMenuSound(0, clip, 2, 44100, 1);
		app.playMenuSound(0);
		assert(app.shared->sound_ready[0] == 1 && app.shared->sound_frames[0] == 2);
		assert(app.shared->sound_pcm[0][0] == -32768 && app.shared->sound_pcm[0][1] == -32768);
		assert(app.shared->sound_pcm[0][2] == 27442 && app.shared->sound_pcm[0][3] == 27442);
		assert(app.shared->sound_queue[0] == 0 && app.shared->sound_write == 1);
		for (int i = 1; i < PN_SOUND_QUEUE; ++i) app.playMenuSound(0);
		bool full = false;
		try { app.playMenuSound(0); } catch (const std::runtime_error&) { full = true; }
		assert(full && app.shared->sound_write == PN_SOUND_QUEUE);
		pn_store(&app.shared->sound_read, PN_SOUND_QUEUE);
		app.playMenuSound(0);
		assert(app.shared->sound_write == PN_SOUND_QUEUE + 1);

		// A 1080p-high companion page is shown full screen, and touches arrive in panel pixels.
		app.playing = true; app.typing = app.menu = false;
		pn_store(&app.shared->companion_enabled, 1);
		app.shared->frame_width = 1240; app.shared->frame_height = 1080;
		pn_store(&app.shared->frame_sequence, 2);
		app.updateShared();
		assert(app.companion && app.companion->w == 1240 && app.companion->h == 1080);
		app.render();
		InputEvent page{}; page.type = InputEvent::TOUCH_DOWN; page.screen = 1;
		page.x = 320 * app.scale; page.y = 450 * app.scale;
		app.event(page);
		assert(app.shared->touch_down && app.shared->touch_x == 480 && app.shared->touch_y == 675);

		// Second screen: the game panel in place of the companion, its tiles, and Off with the backlight.
		app.bottomLight = settings / "bl_power"; app.panelOff = settings / "panel-off";
		app.child = -1; app.games = { settings / "Game.NUP" };
		app.setSecondScreen("panel");
		assert(app.showsPanel() && !pn_load(&app.shared->companion_enabled));
		pn_store(&app.shared->fps10, 298);
		app.sessionRead = {};
		app.updateSession(std::chrono::steady_clock::now());
		assert(app.session.fps == "30 FPS");
		app.render();
		if (const char* preview = getenv("PEANUTS_PREVIEW")) app.snapshot(preview);
		press(app, Key::MENU); press(app, Key::L); letGo(app, Key::MENU);
		assert(app.secondScreen == "companion" && !app.menu && pn_load(&app.shared->capture) == 0);
		press(app, Key::MENU); press(app, Key::L); letGo(app, Key::MENU);
		assert(app.secondScreen == "panel");
		press(app, Key::MENU); press(app, Key::X); letGo(app, Key::MENU);
		assert(app.menu);
		app.setMenu(false);
		InputEvent tile{}; tile.type = InputEvent::TOUCH_UP; tile.screen = 1;
		tile.x = 320 * app.scale; tile.y = 360 * app.scale;
		app.event(tile);
		assert(app.secondScreen == "companion" && !app.showsPanel());
		app.setSecondScreen("panel");
		tile.x = 100 * app.scale;
		app.event(tile);
		assert(app.menu);
		app.setMenu(false);
		app.changeOption(7, 2);
		app.updateBacklight();
		std::string power;
		std::getline(std::ifstream(app.bottomLight), power);
		assert(power == "4" && fs::exists(app.panelOff) && !app.showsPanel());
		app.setMenu(true);
		app.updateBacklight();
		std::getline(std::ifstream(app.bottomLight), power);
		assert(power == "0" && !fs::exists(app.panelOff));

		// The build's stages as the player's five steps, with what each count is of.
		assert(buildStep("rewriting the game's code", "") == 2 && buildStep("checking the saved shaders", "") == 3);
		assert(buildStep("saving the shaders found", "") == 3 && buildStep("saving the shaders: 0 of 54 MB", "") == 4);
		assert(buildStep("checking the 14,439 saved shaders", "") == 4 && buildStep("", "translate") == 4);
		assert(buildStep("listing the build's files", "") == 5);
		int count = 0, of = 0; std::string unit;
		assert(stageCount("gathering the shaders: 8,435 of 14,439", count, of, unit));
		assert(countLine(count, of, unit) == "58 %, 6,004 shaders left");
		assert(stageCount("copying the shaders into the build: 14 of 56 MB", count, of, unit));
		assert(countLine(count, of, unit) == "25 %, 14 of 56 MB");
		assert(!stageCount("reading the 1,443 files that hold shaders", count, of, unit));

		// The loading screen's ground reaches both edges of the wider top screen.
		app.direct = true; app.playing = app.menu = app.typing = false;
		app.games = { settings / "Game.NUP" };
		app.render();
		const int wide = app.backend->width(0);
		const uint32_t* top = app.backend->pixels(0) + (size_t)wide * 6;
		assert((top[6] & 0xffffff) == 0x17161c && (top[wide - 6] & 0xffffff) == 0x17161c);
		// Loading stays on the bottom until the game's first frames.
		app.playing = true; app.started = false;
		pn_store(&app.shared->fps10, 0);
		app.updateShared();
		assert(app.booting() && !app.showsPanel());
		pn_store(&app.shared->fps10, 300);
		app.updateShared();
		assert(!app.booting());
		app.playing = false;
		app.direct = false;

		// The loading screens: building, a count-less start and an error.
		if (const char* preview = getenv("PEANUTS_LOADING"))
		{
			app.backend = std::make_unique<banana::SoftBackend>(640, 640, 480);
			app.scale = 1; app.panelLabels.clear(); app.plates.clear(); app.panelDots.reset();
			app.labels.clear(); app.backgrounds[0].reset(); app.backgrounds[1].reset(); app.art.reset(); app.artRead = false;
			app.direct = true; app.playing = app.menu = app.typing = false;
			app.games = { getenv("PEANUTS_NUP") ? getenv("PEANUTS_NUP") : "Pokemon Brilliant Diamond.nup" };
			app.child = 1; app.building = true; app.step = 4; app.done = 8435; app.total = 14439; app.unit = "shaders";
			app.shownMinutes = 6;
			app.snapshot(std::string(preview) + "-building");
			app.building = false; app.done = app.total = 0;
			app.snapshot(std::string(preview) + "-starting");
			app.child = -1; app.building = true; app.step = 4;
			app.error = "Preparation stopped (status 1). See /data/banana/logs/peanuts-native/prepare-0100000011D90000-1.log";
			app.snapshot(std::string(preview) + "-error");
			app.error.clear();
		}
	}
};

int main(int argc, char** argv)
{
	assert(argc == 2);
	char temporary[] = "/tmp/peanuts-menu-XXXXXX";
	assert(mkdtemp(temporary));
	fs::path root = temporary;
	{
		App app(root, root / "peanuts", root / "roms", argv[1], true);
		fs::create_directories(root / "banana");
		AppTest::run(app);
	}
	fs::remove_all(root);
	puts("Peanuts native menu: passed");
}
