// SPDX-License-Identifier: GPL-3.0-or-later
#include "model.h"
#include "ipc.h"
#include "keyboard.h"
#include "library.h"
#include "board.h"
#include "input.h"
#include "json.h"
#include "soft.h"
#include "menu.h"
#include "menu-plane.h"
#include <cerrno>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <deque>
#include <fstream>
#include <map>
#include <memory>
#include <poll.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <fcntl.h>
#include <unistd.h>

namespace fs = std::filesystem;
using banana::InputEvent;
using banana::Key;
static volatile sig_atomic_t interrupted = 0;
static void stop(int) { interrupted = 1; }
// bananad stops the game's processes for a sleep and continues them after it.
static volatile sig_atomic_t resumed = 0;
static void wake(int) { resumed = 1; }
// What lasts only until a restart (tmpfs).
static const char* const RUN_DIR = "/run/banana/peanuts-native";
rnds::Bitmap pnDecodeJpeg(const std::string& jpeg);	// ui-stb.cpp

// The preparation tools name each stage for their own log. The player sees the Android app's steps and words
// (its Job.STEP_TEXT), "phone" aside.
static const char* const BUILD_STEPS[] = { "Checking the game files", "Converting the game's code", "Finding the shaders",
	"Making shaders for this device", "Finishing up" };
static const int STEP_COUNT = 5;

static int buildStep(const std::string& stage, const std::string& kind)
{
	auto is = [&](const char* start) { return stage.rfind(start, 0) == 0; };
	if (is("copying") || is("listing the build")) return 5;
	if (kind == "translate" || kind == "library" || kind == "check" || kind == "done" || is("checking which") ||
		is("gathering") || is("writing") || is("finishing") || is("saving the shaders:") ||
		(is("checking the ") && stage.size() > 13 && isdigit((unsigned char)stage[13])))
		return 4;
	if (kind == "code" || is("rewriting")) return 2;
	return stage.empty() ? 1 : 3;
}

static std::string grouped(int n)
{
	std::string out = std::to_string(n);
	for (int at = (int)out.size() - 3; at > 0; at -= 3) out.insert(at, ",");
	return out;
}

// The line under the bar, as the Android app words it.
static std::string countLine(int done, int total, const std::string& unit)
{
	std::string line = std::to_string((int)(100LL * done / total)) + " %";
	if (done >= total || unit.empty()) return line;
	if (unit == "shaders") return line + ", " + grouped(total - done) + " shaders left";
	return line + ", " + grouped(done) + " of " + grouped(total) + " " + unit;
}

// "gathering the shaders: 8,435 of 14,439", "copying the shaders into the build: 0 of 56 MB"
static bool stageCount(const std::string& stage, int& done, int& total, std::string& unit)
{
	const size_t colon = stage.find(": "), of = stage.find(" of ", colon == std::string::npos ? 0 : colon);
	if (colon == std::string::npos || of == std::string::npos) return false;
	auto number = [](const std::string& text) {
		long n = 0;
		for (char c : text)
			if (isdigit((unsigned char)c)) { if (n < 100000000) n = n * 10 + (c - '0'); }
			else if (c != ',') break;
		return (int)n;
	};
	const int d = number(stage.substr(colon + 2, of - colon - 2)), t = number(stage.substr(of + 4));
	if (t <= 0 || d > t) return false;
	done = d; total = t;
	unit = stage.size() > 3 && stage.compare(stage.size() - 3, 3, " MB") == 0 ? "MB" : "shaders";
	return true;
}

struct SharedRegion
{
	int fd = -1;
	pn_ui* memory = nullptr;
	~SharedRegion()
	{
		if (memory) munmap(memory, sizeof(pn_ui));
		if (fd >= 0) close(fd);
	}
};

static std::string utf8(const std::u32string& text)
{
	std::string out;
	for (uint32_t c : text)
	{
		if (c < 0x80) out += (char)c;
		else if (c < 0x800) { out += (char)(0xc0 | (c >> 6)); out += (char)(0x80 | (c & 63)); }
		else if (c < 0x10000) { out += (char)(0xe0 | (c >> 12)); out += (char)(0x80 | ((c >> 6) & 63)); out += (char)(0x80 | (c & 63)); }
		else { out += (char)(0xf0 | (c >> 18)); out += (char)(0x80 | ((c >> 12) & 63)); out += (char)(0x80 | ((c >> 6) & 63)); out += (char)(0x80 | (c & 63)); }
	}
	return out;
}

// The in-game menu's rows (the DS menu has room for eight), with the Android app's names for them. The settings that
// aren't here (console language, learning shaders) are in BananaOS's Settings.
struct GameOption
{
	const char* key;
	const char* label;
	const char* fallback;
	std::vector<std::pair<const char*, const char*>> choices;	// stored value, name
};
static const std::vector<GameOption> GAME_OPTIONS = {
	{ "mode", "Console mode", "auto", { { "auto", "Auto" }, { "profile", "Game's own" }, { "handheld", "Handheld" }, { "docked", "Docked" } } },
	{ "scale", "Resolution scale", "1", { { "0.5", "0.5x" }, { "0.75", "0.75x" }, { "1", "1x" }, { "1.25", "1.25x" }, { "1.5", "1.5x" }, { "2", "2x" } } },
	{ "fit", "Display", "fit", { { "fit", "Fit" }, { "full", "Stretch" }, { "fill", "Fill" } } },
	{ "crt", "CRT filter", "0", { { "0", "Off" }, { "1", "Scanlines" }, { "2", "CRT" }, { "3", "Curved CRT" }, { "4", "Dot matrix" }, { "5", "LCD3x" } } },
	{ "fps", "Frame rate cap", "profile", { { "profile", "Default" }, { "30", "30 fps" }, { "60", "60 fps" } } },
	{ "framegen", "Frame generation", "off", { { "off", "Off" }, { "on", "ZeroFG" }, { "lsfg", "LSFG" } } },
	{ "rumble", "Rumble", "on", { { "on", "On" }, { "off", "Off" } } },
	{ "panel", "Second screen", "companion", { { "companion", "Companion" }, { "panel", "Game panel" }, { "off", "Off" } } },
};

class App
{
	friend struct AppTest;
	fs::path app, data, roms, result;
	std::vector<fs::path> games;
	int selected = 0, firstRow = 0;
	banana::Display display;
	MenuPlane topMenu;
	banana::Input input;
	std::unique_ptr<banana::SoftBackend> backend;
	std::shared_ptr<rnds::Font> font, fontMedium;
	std::map<std::string, rnds::TexPtr> labels;
	struct PanelLabel { rnds::TexPtr tex; float width, ox, oy; };
	std::map<std::string, PanelLabel> panelLabels;
	std::map<std::string, std::pair<rnds::TexPtr, std::pair<int, int>>> plates;
	rnds::TexPtr backgrounds[2], companion, panelDots, art;
	bool artRead = false, building = false;
	int step = 0, shownMinutes = 0;
	long long shownTick = 0;
	bool started = false;
	std::string unit;	// what done and total count
	std::chrono::steady_clock::time_point buildStart;
	bool fHeld = false, fUsed = false;
	float scale = 1;
	uint32_t accent = 0xf5cf43;
	bool smoke = false, dirty = true, quitting = false, ready = false, playing = false, menu = false;
	std::string phase = "Choose a game", error, received;
	int done = 0, total = 0, output = -1, selftestFrames = 0;
	pid_t child = -1;
	SharedRegion ipc;
	pn_ui* shared = nullptr;
	uint32_t seenFrame = 0, seenKeyboard = 0, seenState = 0, seenMenu = 0, seenSaveFailures = 0;
	std::chrono::steady_clock::time_point menuAsked;
	peanuts::GameKeyboard keyboard;
	bool typing = false;
	bool direct = false, restarting = false, cancelled = false;
	std::unique_ptr<pn_ui> previewIPC;
	std::string menuMessage;
	std::vector<uint32_t> menuPixels[2];
	std::deque<bmenu_ev> menuEvents;
	bool firstMenuPoll = true, menuEnded = false;
	int previewPolls = 0;
	float pageX = 0, pageY = 0, pageW = 0, pageH = 0;
	std::string secondScreen = "companion";	// "companion", "panel" (the game panel) or "off"
	struct Session { std::string played, clock, battery, fps; } session;
	std::chrono::steady_clock::time_point playStart, sessionRead;
	bool bottomDark = false;
	fs::path bottomLight = "/sys/class/backlight/backlight-bottom/bl_power", panelOff = "/run/banana/panel-off";

	void setSecondScreen(const std::string& value)
	{
		secondScreen = value;
		pn_store(&shared->companion_enabled, value == "companion");
		dirty = true;
	}

	// The game has the top screen but hasn't drawn yet.
	bool booting() const { return direct && playing && !started && !menu && !typing; }

	// The game panel is the bottom screen whenever a game plays and nothing else wants it.
	bool showsPanel() const
	{
		return playing && !booting() && !typing && !menu && secondScreen != "off" &&
			!(companion && pn_load(&shared->companion_enabled));
	}

	// Off means no backlight, not a lit black screen. bananad keeps it off after sleep (/run/banana/panel-off).
	void updateBacklight()
	{
		bool dark = playing && secondScreen == "off" && !booting() && !menu && !typing;
		if (dark == bottomDark) return;
		if (dark)
		{
			std::ofstream marker(panelOff);
			marker << bottomLight.parent_path().string() << "\n";
			if (!marker.flush()) { perror("Peanuts Native: marking the dark panel"); return; }
		}
		else unlink(panelOff.c_str());
		std::ofstream power(bottomLight);
		power << (dark ? "4\n" : "0\n");
		if (!power.flush()) perror("Peanuts Native: switching the bottom backlight");
		bottomDark = dark;
	}

	static std::string batteryText()
	{
		int percent = -1; std::string state;
		std::ifstream("/sys/class/power_supply/battery/capacity") >> percent;
		std::ifstream("/sys/class/power_supply/battery/status") >> state;
		if (percent < 0) return "-";
		return std::to_string(percent) + "%" + (state == "Charging" ? " charging" : "");
	}

	void updateSession(std::chrono::steady_clock::time_point now)
	{
		if (!showsPanel() || now - sessionRead < std::chrono::seconds(1)) return;
		sessionRead = now;
		int minutes = (int)std::chrono::duration_cast<std::chrono::minutes>(now - playStart).count();
		std::time_t wall = std::time(nullptr);
		char clock[8] = "-";
		std::strftime(clock, sizeof clock, "%H:%M", std::localtime(&wall));
		uint32_t fps = pn_load(&shared->fps10);
		Session next = { (minutes >= 60 ? std::to_string(minutes / 60) + " h " : "") + std::to_string(minutes % 60) + " min",
			clock, batteryText(), fps ? std::to_string((fps + 5) / 10) + " FPS" : "-" };
		if (next.played != session.played || next.clock != session.clock || next.battery != session.battery || next.fps != session.fps)
		{ session = next; dirty = true; }
	}

	// Text placed exactly as banana-ui's Settings::text places it (same layout, padding and rounding), so the game
	// panel lines up with the GBA one. align: 0 from x, 1 centred on x, 2 ending at x.
	float panelText(const std::string& text, bool medium, float size, float x, float top, uint32_t color,
		int align = 0, float width = 600, float spacing = 0, bool upper = false)
	{
		std::string key = text + (medium ? "|m" : "|r") + std::to_string(size) + "|" + std::to_string(width) + (upper ? "|u" : "");
		auto it = panelLabels.find(key);
		if (it == panelLabels.end())
		{
			rnds::TextStyle st; st.font = medium ? fontMedium : font; st.size = size;
			st.letterSpacing = spacing; st.upper = upper;
			auto line = rnds::layoutEllipsis(rnds::utf8to32(text), st, (int)width);
			auto bitmap = rnds::renderLine(line, st, scale, st.font->ascent(size));
			if (panelLabels.size() > 128) panelLabels.clear();
			it = panelLabels.emplace(key, PanelLabel{ backend->upload(bitmap.bmp, true), line.width,
				(float)bitmap.padX, (float)bitmap.padY }).first;
		}
		const PanelLabel& l = it->second;
		if (align) x -= align == 1 ? l.width / 2 : l.width;
		backend->draw(l.tex, std::floor(x * scale) - l.ox, std::floor(top * scale) - l.oy, l.tex->w, l.tex->h, rnds::Color::hex(color));
		return l.width;
	}

	// Centred lines of a longer text.
	void panelParagraph(const std::string& text, float size, float top, uint32_t color, int lines)
	{
		rnds::TextStyle st; st.font = font; st.size = size;
		for (const auto& line : rnds::layoutWrap(rnds::utf8to32(text), st, 570, lines))
		{ panelText(utf8(line.text), false, size, 320, top, color, 1); top += size + 8; }
	}

	// The top screen while a game gets ready: its own icon (the .nup holds one) and name.
	void loadingTop()
	{
		panelBackdrop(0);
		if (!artRead)
		{
			artRead = true;
			rnds::Bitmap icon = pnDecodeJpeg(banana::nupIcon(games[selected].string()));
			if (icon.w > 0 && icon.h > 0) art = backend->upload(icon, false);
		}
		if (art)
		{
			plate(212, 62, 216, 216);
			backend->draw(art, std::floor(220 * scale), std::floor(70 * scale), 200 * scale, 200 * scale, rnds::Color(1, 1, 1, 1));
		}
		panelText(gameName(), true, 30, 320, art ? 322 : 196, 0xf1ede2, 1, 580);
		panelText("Nintendo Switch", false, 18, 320, art ? 368 : 242, 0xa39d8e, 1);
		// still text: this frame stays up, unredrawn, from the game taking the screen until it draws
		if (playing || error.empty())
			panelText("Loading...", true, 22, 320, art ? 416 : 290, 0xf1ede2, 1);
	}

	// A count's bar; without one, a block going back and forth, a few steps a second to leave the CPU to the job.
	void progressBar(bool known)
	{
		rect(60, 170, 520, 24, 0x8a8374);
		rect(63, 173, 514, 18, 0x1d1b24);
		if (known) rect(63, 173, 514.0f * done / total, 18, accent);
		else
		{
			const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
				std::chrono::steady_clock::now().time_since_epoch()).count();
			const int at = (int)(ms / 250 % 16);
			rect(63 + (at < 8 ? at : 16 - at) * 49.25f, 173, 120, 18, accent);
		}
	}

	// A button's plate with its key, against the left or the right edge.
	void keyButton(const std::string& key, const char* action, bool right = false)
	{
		rnds::TextStyle st; st.font = fontMedium; st.size = 19;
		const float actionWidth = rnds::layoutEllipsis(rnds::utf8to32(action), st, 200).width;
		st.size = 16;
		const float keyWidth = std::max(24.0f, rnds::layoutEllipsis(rnds::utf8to32(key), st, 200).width + 12);
		const float width = 38 + keyWidth + actionWidth, x = right ? 622 - width : 18;
		plate(x, 422, width, 40);
		rect(x + 15, 431, keyWidth, 23, 0xf1ede2);
		panelText(key, true, 16, x + 15 + keyWidth / 2, 432, 0x17161c, 1);
		panelText(action, true, 19, x + 23 + keyWidth, 431, 0xf1ede2);
	}

	// The bottom screen meanwhile, laid out as the firmware install page (Settings::renderInstall).
	void loadingBottom()
	{
		const uint32_t ink = 0xf1ede2, muted = 0xa39d8e;
		panelBackdrop();
		const bool starting = booting(), failed = !playing && !error.empty(), working = child > 0 && !failed;
		const std::string title = failed ? (building ? std::string(BUILD_STEPS[step - 1]) + " stopped" : "Couldn't start the game") :
			cancelled ? "Cancelling..." : starting ? "Starting the game..." : building ? "Building " + gameName() : "Starting...";
		const bool steps = building && !starting;
		panelText(title, true, 28, 320, 48, ink, 1);
		if (failed) panelParagraph(error, 18, 120, muted, 9);
		else
		{
			if (steps && !cancelled)
			{
				panelText("Step " + std::to_string(step) + " of " + std::to_string(STEP_COUNT), false, 17, 320, 100, muted, 1);
				panelText(BUILD_STEPS[step - 1], true, 24, 320, 126, ink, 1);
			}
			else if (!cancelled)
				panelText(starting ? gameName() : BUILD_STEPS[0], false, 20, 320, 112, muted, 1, 580);
			const bool known = steps && total > 0;
			progressBar(known);
			if (known) panelText(countLine(done, total, unit), true, 20, 320, 208, ink, 1);
			if (steps)
			{
				panelParagraph("This happens once for each game. After that it starts right away.", 17, 262, muted, 3);
				panelParagraph("Keep the device charged and its vents clear. Your .nup file is never changed.",
					17, 322, muted, 2);
				panelText(shownMinutes < 1 ? "Just started" : std::to_string(shownMinutes) + " min so far",
					false, 17, 320, 388, ink, 1);
			}
		}
		// In the game B is the game's, so the way out is the one it keeps: F + START.
		keyButton(starting ? "F + START" : "B", working ? "Cancel" : "Back");
	}

	// What moves on the loading screen without a message from the job.
	void updateLoading(std::chrono::steady_clock::time_point now)
	{
		if (!direct || child <= 0 || (playing && !booting())) return;
		const int minutes = building ? (int)std::chrono::duration_cast<std::chrono::minutes>(now - buildStart).count() : 0;
		const long long tick = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count() / 250;
		const bool moving = playing || !building || total <= 0;
		if (minutes != shownMinutes || (moving && tick != shownTick)) { shownMinutes = minutes; shownTick = tick; dirty = true; }
	}

	// banana-ui's dotted ground (Settings::backdrop) and its plates (the "grid" look's "slot" box).
	void panelBackdrop(int s = 1)
	{
		// coordinates are centred on a wider screen (the top one): the ground starts left of them
		const int left = -backend->originX(s), w = backend->width(0), h = backend->height();
		backend->fill((float)left, 0, backend->width(s), h, rnds::Color::hex(0x17161c));
		if (!panelDots)
		{
			rnds::Bitmap b; b.w = w; b.h = h; b.alpha = true; b.px.assign((size_t)w * h, 0);
			const int gap = (int)(8 * scale), dot = (int)(2 * scale);
			for (int r = 0; r < h; r++) for (int c = 0; c < w; c++)
				if (c % gap < dot && r % gap < dot) b.px[(size_t)r * w + c] = 9;
			panelDots = backend->upload(b, false);
		}
		backend->draw(panelDots, (float)left, 0, w, h, rnds::Color(1, 1, 1, 1));
	}

	void plate(float x, float y, float w, float h)
	{
		const std::string key = std::to_string(w) + "x" + std::to_string(h);
		auto it = plates.find(key);
		if (it == plates.end())
		{
			rnds::BoxStyle st;
			const float d = std::round(3 * scale);
			st.radius = 10 * scale; st.border = std::round(3 * scale);
			st.borderColor = rnds::Color::hex(0xe8e2d3); st.bg = rnds::Color::hex(0x24212c);
			st.shadows = { rnds::Shadow{ d, d, 0, rnds::Color::hex(0x0e0d12), false } };
			auto box = rnds::paintBox(st, (int)std::lround(w * scale), (int)std::lround(h * scale));
			it = plates.emplace(key, std::make_pair(backend->upload(box.bmp, true), std::make_pair(box.originX, box.originY))).first;
		}
		const auto& tex = it->second.first;
		backend->draw(tex, std::floor(x * scale) - it->second.second.first, std::floor(y * scale) - it->second.second.second,
			tex->w, tex->h, rnds::Color(1, 1, 1, 1));
	}

	std::string gameName() const { return games.empty() ? "Game" : games[selected].stem().string(); }

	// The game panel, laid out as banana-ui's (settings_gamepanel.cpp). Switch games have no achievements or save
	// states, so the box shows the session and there are three wider tiles.
	void panelDraw()
	{
		const uint32_t ink = 0xf1ede2, muted = 0xa39d8e;
		panelBackdrop();
		panelText("Nintendo Switch", true, 17, 602, 31, muted, 2);
		panelText(gameName(), true, 22, 38, 28, ink, 0, 390);
		plate(18, 80, 604, 206);
		panelText("This session", true, 15, 40, 96, muted, 0, 560, 1.2f, true);
		const std::pair<const char*, const std::string*> stats[] = { { "Time played", &session.played },
			{ "Clock", &session.clock }, { "Battery", &session.battery }, { "Frame rate", &session.fps } };
		for (int i = 0; i < 4; i++)
		{
			float x = 40 + (i % 2) * 290, y = 136 + (i / 2) * 68;
			panelText(stats[i].first, false, 15, x, y, muted);
			panelText(*stats[i].second, true, 26, x, y + 22, ink);
		}
		static const char* const icons[3][12] = {
			{ "............", "##.#########", "##.#########", "............", "............", "##.#########",
				"##.#########", "............", "............", "##.#########", "##.#########", "............" },
			{ "############", "#..........#", "#..........#", "#..........#", "############", "............",
				"############", "#..........#", "#..######..#", "#..#....#..#", "#..######..#", "############" },
			{ "######......", "#....#......", "#....#...#..", "#....#...##.", "#....#######", "#....#######",
				"#....#...##.", "#....#...#..", "#....#......", "#....#......", "######......", "............" } };
		const char* names[] = { "Menu", "Companion", "Quit" };
		const char* keys[] = { "F + X", "F + L", "F + START" };
		for (int i = 0; i < 3; i++)
		{
			float x = 18 + i * 204;
			uint32_t color = i == 2 ? 0xff8a96 : ink;
			plate(x, 300, 196, 120);
			const float k = std::lround(3 * scale);
			const float ix = std::round((x + 98) * scale) - 6 * k, iy = std::round(316 * scale);
			for (int r = 0; r < 12; r++) for (int c = 0; c < 12; c++)
				if (icons[i][r][c] == '#') backend->fill(ix + c * k, iy + r * k, k, k, rnds::Color::hex(color));
			panelText(names[i], true, 19, x + 98, 360, color, 1);
			panelText(keys[i], false, 14, x + 98, 390, muted, 1);
		}
		const char* hint = secondScreen != "companion" ? "Tap a tile, or hold F with the button under it" :
			seenState == 3 ? "The companion was refused." : seenState == 2 ? "No companion installed for this game." :
			"Waiting for the companion";
		panelText(hint, false, 15, 320, 438, muted, 1);
	}

	void openDisplay()
	{
		std::string why;
		if (!display.open("DSI-1", why)) throw std::runtime_error("Opening the panels: " + why);
		if (!display.masterAtOpen) throw std::runtime_error("The panels are still owned. Launch the game from the Nintendo Switch shelf.");
		backend = std::make_unique<banana::SoftBackend>(display.width(0), display.width(1), display.height());
		scale = display.height() / 480.0f;
		auto a = display.touchTransform(0), b = display.touchTransform(1);
		banana::PanelTouchTransform transforms[] = { a, b };
		input.open("a8c000.i2c", display.contentWidth(), display.height(), transforms, true);
		backgrounds[0].reset(); backgrounds[1].reset(); labels.clear();
		panelLabels.clear(); plates.clear(); panelDots.reset();
		art.reset(); artRead = false;
		fHeld = false;
		dirty = true;
	}

	void label(const std::string& text, float x, float y, float size = 22, uint32_t color = 0xeaf3ed, int width = 590)
	{
		std::string key = text + "|" + std::to_string(size) + "|" + std::to_string(width);
		auto it = labels.find(key);
		if (it == labels.end())
		{
			rnds::TextStyle st; st.font = font; st.size = size * scale;
			auto line = rnds::layoutEllipsis(rnds::utf8to32(text), st, (int)(width * scale));
			auto bitmap = rnds::renderLine(line, st, 1, font->ascent(st.size));
			if (labels.size() > 256) labels.clear();
			it = labels.emplace(key, backend->upload(bitmap.bmp, false)).first;
		}
		backend->draw(it->second, x * scale, y * scale, it->second->w, it->second->h, rnds::Color::hex(color));
	}

	void rect(float x, float y, float w, float h, uint32_t color)
	{
		backend->fill(x * scale, y * scale, w * scale, h * scale, rnds::Color::hex(color));
	}

	void setMenu(bool open)
	{
		menu = open; menuMessage.clear();
		menuAsked = std::chrono::steady_clock::now();
		pn_store(&shared->capture, menu || typing);
		pn_store(&shared->menu_open, menu);
		pn_store(&shared->menu_request, pn_load(&shared->menu_request) + 1);
		dirty = true;
	}

	// A host that never answers the pause must not keep the player from Quit.
	bool menuReady() const
	{
		return pn_load(&shared->menu_response) == pn_load(&shared->menu_request) ||
			std::chrono::steady_clock::now() - menuAsked > std::chrono::seconds(3);
	}

	static std::string trim(std::string text)
	{
		auto first = text.find_first_not_of(" \t\r\n");
		return first == std::string::npos ? "" : text.substr(first, text.find_last_not_of(" \t\r\n") - first + 1);
	}

	// data is Peanuts' folder on the card; settings and logs are BananaOS's, beside every other system's.
	fs::path settingsDir() const { return data.parent_path() / "banana"; }
	fs::path logDir() const { return settingsDir() / "logs/peanuts-native"; }

	std::string option(const char* name, const char* fallback)
	{
		std::string value = fallback, line;
		std::ifstream global(settingsDir() / "peanuts.conf");
		while (std::getline(global, line))
		{
			if (trim(line).rfind("#", 0) == 0) continue;
			auto eq = line.find('=');
			if (eq != std::string::npos && trim(line.substr(0, eq)) == std::string("peanuts_") + name)
				value = trim(line.substr(eq + 1));
		}
		std::ifstream game(settingsDir() / ("switch-per-game-" + std::string(name) + ".conf"));
		if (games.empty()) return value;
		const std::string key = "switch/" + games[selected].filename().string();
		while (std::getline(game, line))
		{
			auto eq = line.rfind(" = ");
			if (eq != std::string::npos && line.substr(0, eq) == key) value = trim(line.substr(eq + 3));
		}
		return value;
	}

	void changeOption(int row, int chosen = -1)
	{
		if (row < 0 || row >= (int)GAME_OPTIONS.size()) throw std::runtime_error("Invalid game-option selection.");
		const GameOption& picked = GAME_OPTIONS[row];
		const std::string name = picked.key;
		std::vector<std::string> values;
		for (const auto& choice : picked.choices) values.push_back(choice.first);
		std::string old = option(picked.key, picked.fallback);
		auto at = std::find(values.begin(), values.end(), old);
		if (chosen < -1 || chosen >= (int)values.size())
			throw std::runtime_error("Invalid game-option selection.");
		std::string value = values[chosen >= 0 ? chosen :
			at == values.end() ? 0 : ((at - values.begin() + 1) % values.size())];
		fs::path path = settingsDir() / ("switch-per-game-" + name + ".conf");
		std::string out, line, key = "switch/" + games[selected].filename().string();
		std::ifstream in(path);
		if (!in && fs::exists(path)) { menuMessage = "Could not read this game's settings."; return; }
		while (std::getline(in, line))
		{
			auto eq = line.rfind(" = ");
			if (eq == std::string::npos || line.substr(0, eq) != key) out += line + "\n";
		}
		out += key + " = " + value + "\n";
		FILE* file = fopen((path.string() + ".new").c_str(), "w");
		if (!file) { menuMessage = "Could not save this game's settings."; perror("Peanuts Native: game settings"); return; }
		bool ok = fwrite(out.data(), 1, out.size(), file) == out.size();
		ok = fflush(file) == 0 && fsync(fileno(file)) == 0 && ok;
		ok = fclose(file) == 0 && ok;
		if (!ok || rename((path.string() + ".new").c_str(), path.c_str()) != 0)
		{ perror("Peanuts Native: saving game settings"); menuMessage = "Could not save this game's settings."; unlink((path.string() + ".new").c_str()); return; }
		menuMessage = "Saved for this game. Restart game to apply.";
		if (name == "panel" && shared) setSecondScreen(value);
	}

	static int menuKey(Key key)
	{
		switch (key)
		{
		case Key::A: return BM_A; case Key::B: return BM_B; case Key::X: return BM_X; case Key::Y: return BM_Y;
		case Key::L: return BM_L; case Key::R: return BM_R; case Key::START: return BM_START; case Key::MENU: return BM_MENU;
		case Key::UP: return BM_UP; case Key::DOWN: return BM_DOWN; case Key::LEFT: return BM_LEFT; case Key::RIGHT: return BM_RIGHT;
		default: return -1;
		}
	}

	void menuInput(const InputEvent& e)
	{
		int key = menuKey(e.key);
		if ((e.type == InputEvent::PRESS || e.type == InputEvent::RELEASE) && key >= 0)
			menuEvents.push_back({ BM_EV_KEY, key, e.type == InputEvent::PRESS, 0, 0 });
		else if (e.screen == 1 && e.type == InputEvent::TOUCH_DOWN)
			menuEvents.push_back({ BM_EV_TOUCH, 0, 1, (int)e.x, (int)e.y });
	}

	int menuPoll(bmenu_ev* e)
	{
		if (firstMenuPoll) { firstMenuPoll = false; return 0; }
		siginfo_t ended{};
		if (!smoke && child > 0 && waitid(P_PID, child, &ended, WEXITED | WNOHANG | WNOWAIT) < 0 && errno != EINTR)
			throw std::runtime_error("Checking the paused game: " + std::string(strerror(errno)));
		if ((interrupted || ended.si_pid || (smoke && ++previewPolls > 1)) && !menuEnded)
		{ menuEnded = true; *e = { BM_EV_KEY, BM_MENU, 1, 0, 0 }; return 1; }
		if (menuEvents.empty() && !smoke)
		{
			int fds[64], n = input.fds(fds, 64);
			std::vector<pollfd> watched;
			for (int i = 0; i < n; ++i) watched.push_back({ fds[i], POLLIN, 0 });
			watched.push_back({ display.pollFd(), POLLIN, 0 });
			if (output >= 0) watched.push_back({ output, POLLIN, 0 });
			if (poll(watched.data(), watched.size(), 0) < 0 && errno != EINTR)
				throw std::runtime_error("Reading menu input: " + std::string(strerror(errno)));
			for (const auto& p : watched) if (p.revents)
			{
				if (p.fd == display.pollFd()) display.handleEvents();
				else if (p.fd == output) receive();
				else input.read(p.fd, [&](const InputEvent& event) { menuInput(event); });
			}
			if (input.rescanDue())
			{
				banana::PanelTouchTransform transforms[] = { display.touchTransform(0), display.touchTransform(1) };
				input.open("a8c000.i2c", display.contentWidth(), display.height(), transforms, true);
			}
		}
		if (menuEvents.empty()) return 0;
		*e = menuEvents.front(); menuEvents.pop_front(); return 1;
	}

	void showMenu(int panel)
	{
		int w = backend->width(1), h = backend->height();
		if (panel == 0 && !smoke) { topMenu.show(menuPixels[0].data(), w, h); return; }
		rnds::Bitmap frame; frame.w = backend->width(panel); frame.h = h;
		frame.px.resize((size_t)frame.w * h * 4);
		auto dst = reinterpret_cast<uint32_t*>(frame.px.data());
		int offset = (frame.w - w) / 2;
		for (int y = 0; y < h; ++y) for (int x = 0; x < frame.w; ++x)
		{
			uint32_t pixel = x >= offset && x < offset + w ? menuPixels[panel][(size_t)y * w + x - offset] : 0xaa000000;
			if (panel == 0)
			{
				unsigned alpha = pixel >> 24;
				pixel = (((pixel >> 16) & 255) + 60 * (255 - alpha) / 255) << 16 |
					(((pixel >> 8) & 255) + 70 * (255 - alpha) / 255) << 8 | ((pixel & 255) + 80 * (255 - alpha) / 255);
			}
			dst[(size_t)y * frame.w + x] = 0xff000000 | pixel;
		}
		backend->beginScreen(panel);
		backend->draw(backend->upload(frame, false), -backend->originX(panel), 0, frame.w, h, rnds::Color(1, 1, 1, 1));
		backend->endScreen();
		if (!smoke)
		{
			while (display.flipPending())
			{
				pollfd p{ display.pollFd(), POLLIN, 0 };
				int r = poll(&p, 1, 1000);
				if (r < 0 && errno == EINTR) continue;
				if (r <= 0) throw std::runtime_error("The bottom-panel menu flip did not finish.");
				display.handleEvents();
			}
			const uint32_t* pixels[] = { backend->pixels(0), backend->pixels(1) };
			banana::Damage damage[] = { backend->takeDamage(0), backend->takeDamage(1) };
			if (!display.present(pixels, damage)) throw std::runtime_error("Presenting the bottom-panel menu.");
		}
	}

	void loadMenuSound(int id, const int16_t* pcm, int frames, int rate, int channels)
	{
		if (id < 0 || id >= PN_SOUND_COUNT || frames <= 0 || frames > PN_SOUND_FRAMES || rate <= 0 || rate > 192000 || (channels != 1 && channels != 2))
			throw std::runtime_error("The DS menu sound exceeds its shared buffer.");
		int outputFrames = (int)((double)frames * 48000 / rate);
		if (outputFrames <= 0 || outputFrames > PN_SOUND_FRAMES)
			throw std::runtime_error("The resampled DS menu sound exceeds its shared buffer.");
		// Match BananaDS's linear 48 kHz stereo conversion rather than SDL's different resampler.
		for (int i = 0; i < outputFrames; ++i)
		{
			double source = (double)i * rate / 48000;
			int j = (int)source; double fraction = source - j;
			for (int c = 0; c < 2; ++c)
			{
				int channel = channels > 1 ? c : 0;
				int a = pcm[(size_t)std::min(j, frames - 1) * channels + channel];
				int b = pcm[(size_t)std::min(j + 1, frames - 1) * channels + channel];
				shared->sound_pcm[id][i * 2 + c] = (int16_t)(a + (b - a) * fraction);
			}
		}
		shared->sound_frames[id] = outputFrames;
		pn_store(&shared->sound_ready[id], 1);
	}

	void playMenuSound(int id)
	{
		if (id < 0 || id >= PN_SOUND_COUNT) throw std::runtime_error("Invalid menu-sound selection.");
		uint32_t write = pn_load(&shared->sound_write), read = pn_load(&shared->sound_read);
		if (write - read >= PN_SOUND_QUEUE) throw std::runtime_error("The menu-sound queue is full.");
		shared->sound_queue[write % PN_SOUND_QUEUE] = id;
		pn_store(&shared->sound_write, write + 1);
	}

	void initMenu()
	{
		int w = backend->width(1), h = backend->height();
		for (auto& pixels : menuPixels) pixels.resize((size_t)w * h);
		bmenu_host host{}; host.ctx = this;
		host.rom = games.empty() ? "Peanuts.nup" : games[selected].c_str();
		host.top_overlay = 1;
		host.canvas = [](void* ctx, int panel, uint32_t** px, int* pitch, int* w, int* h) {
			auto& a = *static_cast<App*>(ctx); *w = a.backend->width(1); *h = a.backend->height();
			*pitch = *w * 4; *px = a.menuPixels[panel].data(); return 0;
		};
		host.show = [](void* ctx, int panel, int) { static_cast<App*>(ctx)->showMenu(panel); };
		host.poll = [](void* ctx, bmenu_ev* e) { return static_cast<App*>(ctx)->menuPoll(e); };
		host.battery = [](void*, int* charging) {
			int percent = -1; std::string state;
			std::ifstream("/sys/class/power_supply/battery/capacity") >> percent;
			std::ifstream("/sys/class/power_supply/battery/status") >> state;
			*charging = state == "Charging" || state == "Full"; return percent;
		};
		host.quit = [](void* ctx) { static_cast<App*>(ctx)->cancelJob(); };
		host.restart = [](void* ctx) { auto& a = *static_cast<App*>(ctx); a.restarting = true; a.cancelJob(); };
		host.companion_toggle = [](void* ctx) {
			auto& a = *static_cast<App*>(ctx); a.setSecondScreen(a.secondScreen == "companion" ? "panel" : "companion");
		};
		host.hotkey = [](void*, int i, const char** keys, const char** what) {
			const char* k[] = { "F / HOME", "START", "A", "B" };
			const char* v[] = { "Menu / resume", "Resume game", "Select", "Back / resume" };
			if (i < 0 || i >= 4) return 0;
			*keys = k[i]; *what = v[i]; return 1;
		};
		host.sound_load = [](void* ctx, int id, const int16_t* pcm, int frames, int rate, int channels) {
			static_cast<App*>(ctx)->loadMenuSound(id, pcm, frames, rate, channels);
		};
		host.sound_play = [](void* ctx, int id) { static_cast<App*>(ctx)->playMenuSound(id); };
		host.log = [](void*, const char* line) { fputs(line, stderr); };
		host.opt_count = [](void*) { return (int)GAME_OPTIONS.size(); };
		host.opt_label = [](void*, int i) { return GAME_OPTIONS[i].label; };
		host.opt_values = [](void*, int i) { return (int)GAME_OPTIONS[i].choices.size(); };
		host.opt_value_name = [](void*, int i, int v) { return GAME_OPTIONS[i].choices[v].second; };
		host.opt_get = [](void* ctx, int i) {
			const GameOption& o = GAME_OPTIONS[i];
			const std::string value = static_cast<App*>(ctx)->option(o.key, o.fallback);
			for (int j = 0; j < (int)o.choices.size(); ++j) if (value == o.choices[j].first) return j;
			throw std::runtime_error("Invalid saved game-option value.");
		};
		host.opt_set = [](void* ctx, int i, int v) {
			auto& a = *static_cast<App*>(ctx); a.changeOption(i, v);
			if (a.menuMessage != "Saved for this game. Restart game to apply.") throw std::runtime_error(a.menuMessage);
		};
		bmenu_init(&host);
	}

	void runMenu()
	{
		firstMenuPoll = true; menuEnded = false; previewPolls = 0; menuEvents.clear();
		if (!bmenu_run(0)) throw std::runtime_error("The DS menu could not load its fonts or panel buffers.");
		if (!smoke) topMenu.hide();
		setMenu(false);
	}

	void background(int s)
	{
		if (!backgrounds[s])
		{
			rnds::BoxStyle st; st.bg = rnds::Color::hex(0x211e28); st.dither = true; st.ditherScale = scale;
			backgrounds[s] = backend->upload(rnds::paintBox(st, backend->width(s), backend->height()).bmp, false);
		}
		backend->draw(backgrounds[s], (float)-backend->originX(s), 0, backend->width(s), backend->height(), rnds::Color(1, 1, 1, 1));
	}

	void render()
	{
		// the keyboard draws both screens itself (the top one is the game's while it plays)
		if (keyboard.view) keyboard.view->render();
		else for (int s = 0; s < 2; s++)
		{
			backend->beginScreen(s);
			// Started from the shelf (always, on the device): the game's art above, progress or the error below.
			if (direct && (s == 0 || !playing || booting()))
			{
				if (s == 0) loadingTop(); else loadingBottom();
				backend->endScreen(); continue;
			}
			background(s);
			if (s == 0)
			{
				label("PEANUTS NATIVE", 24, 20, 32);
				label("Your games, on BananaOS", 24, 58, 16, 0xb5cbbb);
				if (!games.empty()) label(games[selected].stem().string(), 24, 125, 28);
				label(error.empty() ? phase : "The game could not start", 24, 191, 24, error.empty() ? 0xeaf3ed : 0xffc18c);
				if (!error.empty())
				{
					rnds::TextStyle st; st.font = font; st.size = 20 * scale;
					auto lines = rnds::layoutWrap(rnds::utf8to32(error), st, (int)(580 * scale), 6);
					float y = 236;
					for (const auto& line : lines) { label(utf8(line.text), 24, y, 20, 0xffd3ab); y += 28; }
				}
				else if (total > 0)
				{
					rect(24, 248, 590, 18, 0x2b4739);
					rect(24, 248, 590.0f * done / total, 18, accent);
					label(std::to_string(done) + " / " + std::to_string(total), 24, 283, 20);
				}
				label("First launch builds code and shaders.", 24, 393, 20, 0xb5cbbb);
				label("Your NUP stays unchanged. Later launches reuse the build.", 24, 425, 18, 0xb5cbbb);
			}
			else if (playing)
			{
				if (menu) { label("Pausing...", 24, 18, 24); backend->endScreen(); continue; }
				if (secondScreen == "off") rect(0, 0, 640, 480, 0x000000);
				else if (companion && pn_load(&shared->companion_enabled))
				{
					// The whole screen, fitted the same way the runtime fits it, so touches line up.
					float fit = std::min(640.0f / companion->w, 480.0f / companion->h);
					pageW = companion->w * fit; pageH = companion->h * fit;
					pageX = (640 - pageW) / 2; pageY = (480 - pageH) / 2;
					backend->draw(companion, pageX * scale, pageY * scale, pageW * scale, pageH * scale, rnds::Color(1, 1, 1, 1));
				}
				else if (showsPanel()) panelDraw();
			}
			else if (child > 0)
			{
				label("BUILDING", 24, 22, 28);
				label("Preparing your game", 24, 142, 26);
				label("This can take several minutes.", 24, 193, 22, 0xb5cbbb);
				label("Leave the device open and well ventilated.", 24, 234, 20, 0xb5cbbb);
				label("B Cancel", 24, 433, 22);
			}
			else
			{
				label("GAMES", 24, 22, 28);
				if (games.empty()) { label("No NUP files yet", 24, 142, 26); label(roms.string(), 24, 193, 20, 0xb5cbbb); }
				else for (int r = 0; r < 6 && firstRow + r < (int)games.size(); r++)
				{
					int i = firstRow + r;
					rect(16, 96 + 49 * r, 608, 45, i == selected ? accent : 0x2b4739);
					label(games[i].stem().string(), 27, 103 + 49 * r, 22, i == selected ? 0x14271b : 0xeaf3ed);
				}
				label("A Play   X Refresh   START Close", 24, 433, 21);
			}
			backend->endScreen();
		}
		if (!smoke)
		{
			const uint32_t* pixels[] = { backend->pixels(0), backend->pixels(1) };
			banana::Damage damage[] = { backend->takeDamage(0), backend->takeDamage(1) };
			if (!display.present(pixels, damage)) backend->invalidate();
		}
		dirty = false;
	}

	void spawn(bool game)
	{
		int pipefd[2];
		if (pipe2(pipefd, O_CLOEXEC) < 0) throw std::runtime_error("Creating the job pipe: " + std::string(strerror(errno)));
		int lease = -1;
		if (game)
		{
			initMenu(); bmenu_session_start();
			lease = topMenu.lease(display);
			if (lease < 0) { close(pipefd[0]); close(pipefd[1]); throw std::runtime_error("The top screen could not be leased."); }
			pn_store(&shared->state, 0); pn_store(&shared->frame_sequence, 0);
			pn_store(&shared->keyboard_request, 0); pn_store(&shared->keyboard_response, 0);
			pn_store(&shared->capture, 0);
			pn_store(&shared->menu_request, 0); pn_store(&shared->menu_response, 0); pn_store(&shared->menu_open, 0);
			pn_store(&shared->save_failures, 0); seenSaveFailures = 0;
			pn_store(&shared->sound_write, 0); pn_store(&shared->sound_read, 0); pn_store(&shared->sound_error, 0);
			setSecondScreen(option("panel", "companion"));
			pn_store(&shared->fps10, 0);
			playStart = std::chrono::steady_clock::now(); sessionRead = {}; session = {};
			started = false;
			companion.reset(); seenFrame = seenKeyboard = seenState = seenMenu = 0;
		}
		cancelled = false;
		child = fork();
		if (child == 0)
		{
			// The game stays in our group: bananad pauses that group for a sleep, and a game in a session of its
			// own ran on with the lid shut on the charger. A preparation has its own, to be stopped with its tools.
			if (!game && setsid() < 0) _exit(126);
			close(pipefd[0]);
			if (dup2(pipefd[1], STDOUT_FILENO) < 0) _exit(126);
			if (game && dup2(pipefd[1], STDERR_FILENO) < 0) _exit(126);
			close(pipefd[1]);
			std::string python = (app / "bin/python3").string();
			if (!fs::exists(python)) python = "/usr/bin/python3";
			std::string script = (app / (game ? "launch.py" : "prepare.py")).string();
			if (game)
			{
				fcntl(lease, F_SETFD, 0); fcntl(ipc.fd, F_SETFD, 0);
				setenv("BANANA_DRM_LEASE_FD", std::to_string(lease).c_str(), 1);
				setenv("BANANA_DRM_LEASE_DEV", display.devicePath().c_str(), 1);
				setenv("PEANUTS_UI_FD", std::to_string(ipc.fd).c_str(), 1);
				setenv("LD_PRELOAD", (app / "lib/banana-leaseshim.so").c_str(), 1);
				if (selftestFrames)
				{
					setenv("SDL_VIDEODRIVER", "kmsdrm", 1); setenv("SDL_AUDIODRIVER", "alsa", 1);
					setenv("SDL_KMSDRM_DEVICE_INDEX", "1", 1);
					fs::path selftest = fs::path(RUN_DIR) / "selftest";
					setenv("XDG_CACHE_HOME", (data / "cache/menu").c_str(), 1);
					setenv("HOME", (selftest / "home").c_str(), 1);
					setenv("TMPDIR", (selftest / "tmp").c_str(), 1);
					int log = open((logDir() / "vk-selftest.log").c_str(), O_WRONLY | O_CREAT | O_APPEND, 0600);
					if (log < 0) { perror("Peanuts Native: opening selftest log"); _exit(126); }
					if (dup2(log, STDOUT_FILENO) < 0 || dup2(log, STDERR_FILENO) < 0) _exit(126);
					close(log);
					if (chdir(selftest.c_str()) < 0) { perror("Peanuts Native: opening selftest directory"); _exit(126); }
					std::string host = (app / "bin/nxhost_generic").string(), frames = std::to_string(selftestFrames);
					execl(host.c_str(), host.c_str(), "--vk-selftest", frames.c_str(), (char*)nullptr);
					perror("Peanuts Native: executing Vulkan selftest"); _exit(126);
				}
				execl(python.c_str(), python.c_str(), "-I", script.c_str(), "--app", app.c_str(),
					"--data", data.c_str(), result.c_str(), (char*)nullptr);
			}
			else execl(python.c_str(), python.c_str(), "-I", script.c_str(), "--app", app.c_str(),
				"--data", data.c_str(), "--result", result.c_str(), games[selected].c_str(), (char*)nullptr);
			perror("Peanuts Native: executing the job"); _exit(126);
		}
		close(pipefd[1]);
		if (lease >= 0) close(lease);
		if (child < 0) { close(pipefd[0]); throw std::runtime_error("Starting the job: " + std::string(strerror(errno))); }
		output = pipefd[0]; fcntl(output, F_SETFL, O_NONBLOCK);
		playing = game; dirty = true;
	}

	void startGame()
	{
		if (games.empty() || child > 0) return;
		error.clear(); done = total = 0; ready = false; received.clear();
		building = cancelled = false; step = shownMinutes = 0;
		phase = "Checking the game";
		spawn(false);
	}

	// Back from a sleep the game goes on, unless the player wants it to wait in its menu.
	void resume()
	{
		if (playing && !menu && !typing && option("pause", "off") == "on") setMenu(true);
	}

	void cancelJob()
	{
		cancelled = true;
		// Preparation is told through its supervisor alone, which stops its workers: a signal to the whole group could
		// end one before the supervisor had seen the workers it started in sessions of their own.
		if (child > 0 && kill(child, SIGTERM) < 0 && errno != ESRCH)
			throw std::runtime_error("Stopping the game: " + std::string(strerror(errno)));
		phase = "Stopping"; dirty = true;
	}

	void keyboardResult(banana::Settings::Result result)
	{
		bool accepted; std::string value;
		if (!keyboard.done(result, accepted, value)) return;
		if (value.size() >= sizeof shared->keyboard_text) { accepted = false; value.clear(); }
		memcpy(shared->keyboard_text, value.c_str(), value.size() + 1);
		shared->keyboard_accepted = accepted;
		pn_store(&shared->keyboard_response, seenKeyboard);
		typing = false; pn_store(&shared->capture, menu); dirty = true;
		backend->invalidate();
	}

	void event(const InputEvent& e)
	{
		if (e.type == InputEvent::PRESS)
		{
			if (typing)
				keyboardResult(keyboard.view->press(e.key));
			else if (playing)
			{
				if (e.key == Key::MENU)
				{
					// F alone opens the menu on release, so it can be held with a button; the game must not see that button.
					if (menu) setMenu(false);
					else { fHeld = true; fUsed = false; pn_store(&shared->capture, 1); }
				}
				else if (fHeld)
				{
					fUsed = true;
					if (e.key == Key::X) { fHeld = false; setMenu(true); }
					else if (e.key == Key::L && secondScreen != "off")
						setSecondScreen(secondScreen == "companion" ? "panel" : "companion");
					else if (e.key == Key::START) cancelJob();
				}
			}
			else if (child > 0) { if (e.key == Key::B) cancelJob(); }
			else if (direct)
			{
				if (e.key == Key::A) startGame();
				if (e.key == Key::START || e.key == Key::B) quitting = true;
			}
			else
			{
				if (e.key == Key::UP && selected > 0) selected--;
				if (e.key == Key::DOWN && selected + 1 < (int)games.size()) selected++;
				if (e.key == Key::A) startGame();
				if (e.key == Key::X) { games = peanuts::gamesIn(roms); selected = 0; }
				if (e.key == Key::START || e.key == Key::B) quitting = true;
				firstRow = std::max(0, std::min(firstRow, selected)); if (selected >= firstRow + 6) firstRow = selected - 5;
			}
			dirty = true;
		}
		else if (e.type == InputEvent::RELEASE && e.key == Key::MENU && fHeld)
		{
			fHeld = false;
			pn_store(&shared->capture, menu || typing);
			if (!fUsed && playing) setMenu(true);
		}
		if (e.screen != 1) return;
		float x = e.x / scale, y = e.y / scale;
		if (typing && (e.type == InputEvent::TOUCH_DOWN || e.type == InputEvent::TOUCH_UP))
		{
			// (the keyboard takes device pixels)
			keyboardResult(keyboard.view->touch(e.x, e.y, e.type == InputEvent::TOUCH_DOWN));
			dirty = true;
		}
		else if (!typing && playing && companion && pn_load(&shared->companion_enabled) && !menu &&
			(e.type == InputEvent::TOUCH_DOWN || e.type == InputEvent::TOUCH_MOVE || e.type == InputEvent::TOUCH_UP))
		{
			if (x >= pageX && x <= pageX + pageW && y >= pageY && y <= pageY + pageH)
			{
				// Panel pixels: the runtime maps them onto its page itself.
				shared->touch_x = (int)(x * shared->width / 640);
				shared->touch_y = (int)(y * shared->height / 480);
				shared->touch_down = e.type != InputEvent::TOUCH_UP;
				pn_store(&shared->touch_sequence, pn_load(&shared->touch_sequence) + 1);
			}
			else if (e.type == InputEvent::TOUCH_UP)
			{ shared->touch_down = 0; pn_store(&shared->touch_sequence, pn_load(&shared->touch_sequence) + 1); }
		}
		else if (e.type == InputEvent::TOUCH_UP)
		{
			if (showsPanel() && y >= 300 && y < 420 && x >= 18 && x < 622)
			{
				int tile = std::min(2, (int)((x - 18) / 204));
				if (tile == 0) setMenu(true);
				else if (tile == 1) setSecondScreen("companion");
				else cancelJob();
				dirty = true;
			}
			else if (booting() && y >= 408 && x < 240) cancelJob();
			else if (child > 0 && !playing && y >= 408) cancelJob();
			else if (direct && child < 0 && y >= 408) quitting = true;
			else if (child < 0 && y >= 96 && y < 390)
			{
				int i = firstRow + (int)((y - 96) / 49);
				if (i < (int)games.size()) { selected = i; dirty = true; startGame(); }
			}
		}
	}

	void receive()
	{
		char buffer[4096]; ssize_t n;
		while ((n = read(output, buffer, sizeof buffer)) > 0)
		{
			if (playing)
			{
				error.append(buffer, (size_t)n);
				if (error.size() > 1024) error.resize(1024);
				dirty = true;
				continue;
			}
			received.append(buffer, (size_t)n);
			if (received.size() > 65536) throw std::runtime_error("The preparation job returned an oversized message.");
			size_t end;
			while ((end = received.find('\n')) != std::string::npos)
			{
				std::string line = received.substr(0, end); received.erase(0, end + 1);
				auto message = banana::parseJson(line);
				if (!message || !message->isObj()) throw std::runtime_error("The preparation job returned an invalid message.");
				std::string type = message->str("type");
				if (type == "phase")
				{
					phase = message->str("text"); done = total = 0;
					if (phase == "Building code and shaders")
					{ building = true; step = 1; buildStart = std::chrono::steady_clock::now(); }
					else if (building)
					{ step = std::max(step, buildStep(phase, "")); stageCount(phase, done, total, unit); }
				}
				else if (type == "error") error = message->str("text");
				else if (type == "progress")
				{
					done = (int)message->num("done"); total = (int)message->num("total");
					const std::string kind = message->str("what");
					unit = kind.empty() ? "files" : kind == "code" ? "" : kind == "MB" ? "MB" : "shaders";
					if (building) step = std::max(step, buildStep("", kind));
				}
				else if (type == "ready") ready = true;
				else if (type == "cancelled") phase = "Build cancelled";
				dirty = true;
			}
		}
		if (n < 0 && errno != EAGAIN && errno != EINTR) throw std::runtime_error("Reading the job: " + std::string(strerror(errno)));
		if (n == 0) { close(output); output = -1; }
	}

	void updateShared()
	{
		uint32_t response = pn_load(&shared->menu_response);
		if (response != seenMenu) { seenMenu = response; dirty = true; }
		uint32_t state = pn_load(&shared->state);
		if (state != seenState) { seenState = state; dirty = true; }
		if (!started && pn_load(&shared->fps10)) { started = true; dirty = true; }
		uint32_t failures = pn_load(&shared->save_failures);
		if (failures != seenSaveFailures && !typing)
		{
			seenSaveFailures = failures;
			if (!menu) setMenu(true);
			menuMessage = "The game could not save. Check the card's free space."; dirty = true;
		}
		uint32_t request = pn_load(&shared->keyboard_request);
		if (request != seenKeyboard)
		{
			seenKeyboard = request; typing = true;
			keyboard.open(backend.get(), gameName(), shared->keyboard_title, shared->keyboard_initial,
				shared->keyboard_min, shared->keyboard_max);
			pn_store(&shared->capture, 1); dirty = true;
		}
		uint32_t sequence = pn_load(&shared->frame_sequence);
		if (!(sequence & 1) && sequence != seenFrame && sequence > 0)
		{
			rnds::Bitmap frame; frame.w = shared->frame_width; frame.h = shared->frame_height;
			if (frame.w <= 0 || frame.h <= 0 || frame.w > PN_FRAME_WIDTH || frame.h > PN_FRAME_HEIGHT)
				throw std::runtime_error("The companion returned an invalid frame size.");
			frame.px.assign(shared->pixels, shared->pixels + (size_t)frame.w * frame.h * 4);
			if (pn_load(&shared->frame_sequence) == sequence)
			{ companion = backend->upload(frame, false); seenFrame = sequence; dirty = true; }
		}
	}

public:
	App(fs::path app_, fs::path data_, fs::path roms_, const fs::path& font_, bool smoke_)
		: app(std::move(app_)), data(std::move(data_)), roms(std::move(roms_)), smoke(smoke_)
	{
		font = rnds::Font::load(font_.string());
		if (!font) throw std::runtime_error("The app's Pixelify Sans font could not be loaded.");
		fs::path medium = font_.parent_path() / "PixelifySans-Medium.ttf";
		fs::path sounds = smoke ? font_.parent_path().parent_path() / "sounds" : app / "sounds";
		if (!fs::is_regular_file(medium)) throw std::runtime_error("The DS menu's Pixelify Sans Medium font is missing.");
		fontMedium = rnds::Font::load(medium.string());
		if (!fontMedium) throw std::runtime_error("The app's Pixelify Sans Medium font could not be loaded.");
		for (const char* name : { "scroll.wav", "select.wav", "back.wav" })
			if (!fs::is_regular_file(sounds / name)) throw std::runtime_error("The DS menu's sound clip is missing: " + std::string(name));
		setenv("BANANADS_MENU_FONT", medium.c_str(), 1);
		setenv("BANANADS_MENU_FONT_REG", font_.c_str(), 1);
		setenv("BANANADS_MENU_SOUNDS", sounds.c_str(), 1);
		if (smoke) games = peanuts::gamesIn(roms);
		if (smoke)
		{
			backend = std::make_unique<banana::SoftBackend>(1200, 960, 720);
			previewIPC = std::make_unique<pn_ui>(); shared = previewIPC.get();
			shared->version = PN_UI_VERSION; shared->width = 960; shared->height = 720;
			shared->companion_enabled = 1;
		}
		else
		{
			if (banana::detectBoard() != "rgdds") throw std::runtime_error("This build is for the RG DDS only.");
			fs::create_directories(RUN_DIR); result = fs::path(RUN_DIR) / ("launch-" + std::to_string(getpid()) + ".json");
			std::string name = (fs::path(RUN_DIR) / ".ui-XXXXXX").string();
			ipc.fd = mkstemp(name.data());
			if (ipc.fd < 0) throw std::runtime_error("Creating companion IPC: " + std::string(strerror(errno)));
			unlink(name.c_str()); fcntl(ipc.fd, F_SETFD, FD_CLOEXEC);
			if (ftruncate(ipc.fd, sizeof(pn_ui)) != 0) throw std::runtime_error("Sizing companion IPC: " + std::string(strerror(errno)));
			void* memory = mmap(nullptr, sizeof(pn_ui), PROT_READ | PROT_WRITE, MAP_SHARED, ipc.fd, 0);
			if (memory == MAP_FAILED) throw std::runtime_error("Mapping companion IPC: " + std::string(strerror(errno)));
			shared = ipc.memory = (pn_ui*)memory; shared->version = PN_UI_VERSION; shared->width = 960; shared->height = 720;
			openDisplay();
			std::ifstream settings("/data/banana/settings.conf"); std::string line;
			while (std::getline(settings, line))
			{
				auto eq = line.find('=');
				if (eq == std::string::npos || trim(line.substr(0, eq)) != "accent") continue;
				// one of Banana's names (yellow, purple, ...)
				if (rnds::setAccent(trim(line.substr(eq + 1)))) accent = rnds::accent.base;
			}
		}
		scale = backend->height() / 480.0f;
	}

	~App()
	{
		if (child > 0)
		{
			kill(child, SIGTERM);
			for (int i = 0; i < 50; i++) { if (waitpid(child, nullptr, WNOHANG) == child) { child = -1; break; } usleep(100000); }
			if (child > 0) { kill(playing ? child : -child, SIGKILL); while (waitpid(child, nullptr, 0) < 0 && errno == EINTR) {} }
		}
		if (output >= 0) close(output);
		if (!result.empty()) unlink(result.c_str());
		playing = false; updateBacklight();
	}

	void snapshot(const std::string& prefix, bool paused = false)
	{
		if (paused) { playing = true; initMenu(); setMenu(true); pn_store(&shared->menu_response, pn_load(&shared->menu_request)); runMenu(); }
		else render();
		for (int s = 0; s < 2; s++)
		{
			std::ofstream f(prefix + (s ? "-bottom.ppm" : "-top.ppm"), std::ios::binary);
			if (!f) throw std::runtime_error("Writing the preview.");
			f << "P6\n" << backend->width(s) << " " << backend->height() << "\n255\n";
			const uint32_t* p = backend->pixels(s);
			for (int i = 0; i < backend->width(s) * backend->height(); i++)
			{ char rgb[] = { (char)(p[i] >> 16), (char)(p[i] >> 8), (char)p[i] }; f.write(rgb, 3); }
			if (!f) throw std::runtime_error("Writing the preview.");
		}
	}

	// --smoke with --game: the loading screens for that game.
	void previewLoading(const fs::path& game, const std::string& prefix)
	{
		direct = true; games = { game }; selected = 0;
		snapshot(prefix);
	}

	void vkSelftest(int frames)
	{
		fs::create_directories(logDir()); fs::create_directories(data / "cache/menu");
		fs::create_directories(fs::path(RUN_DIR) / "selftest/home"); fs::create_directories(fs::path(RUN_DIR) / "selftest/tmp");
		selftestFrames = frames; phase = "Checking Vulkan presentation"; spawn(true); run();
	}

	void play(const fs::path& game)
	{
		if (!fs::is_regular_file(game)) throw std::runtime_error("The NUP file does not exist.");
		direct = true; games = { fs::absolute(game) }; selected = firstRow = 0;
		startGame(); run();
	}

	void run()
	{
		while (!quitting && !interrupted)
		{
			if (resumed) { resumed = 0; resume(); }
			if (playing) updateShared();
			updateBacklight();
			updateSession(std::chrono::steady_clock::now());
			updateLoading(std::chrono::steady_clock::now());
			if (playing && menu && menuReady()) runMenu();
			if (dirty && !display.flipPending()) render();
			int fds[64], n = input.fds(fds, 64);
			std::vector<pollfd> watched;
			for (int i = 0; i < n; i++) watched.push_back({ fds[i], POLLIN, 0 });
			watched.push_back({ display.pollFd(), POLLIN, 0 });
			if (output >= 0) watched.push_back({ output, POLLIN, 0 });
			int rc = poll(watched.data(), watched.size(), child > 0 ? (playing ? 33 : 250) : -1);
			if (rc < 0 && errno != EINTR) throw std::runtime_error("Waiting for input: " + std::string(strerror(errno)));
			for (const auto& p : watched) if (p.revents)
			{
				if (p.fd == display.pollFd()) display.handleEvents();
				else if (p.fd == output) receive();
				else input.read(p.fd, [&](const InputEvent& e) { event(e); });
			}
			if (input.rescanDue())
			{
				auto a = display.touchTransform(0), b = display.touchTransform(1);
				banana::PanelTouchTransform transforms[] = { a, b };
				input.open("a8c000.i2c", display.contentWidth(), display.height(), transforms, true);
			}
			int status;
			pid_t ended = child > 0 ? waitpid(child, &status, WNOHANG) : 0;
			if (ended < 0 && errno != EINTR) throw std::runtime_error("Waiting for the game: " + std::string(strerror(errno)));
			if (ended == child && child > 0)
			{
				if (output >= 0) receive();
				child = -1;
				if (output >= 0) { close(output); output = -1; }
				if (playing)
				{
					playing = typing = menu = false;
					keyboard.view.reset();
					if (restarting) { restarting = false; error.clear(); spawn(true); continue; }
					if (direct)
					{
						if (!cancelled && (!WIFEXITED(status) || WEXITSTATUS(status)))
							throw std::runtime_error(error.empty() ? "The game stopped. Its log is in " + (logDir() / "games").string() : error);
						quitting = true; continue;
					}
					input.close(); display.close(); openDisplay(); phase = "Choose a game";
					if (error.empty() && (!WIFEXITED(status) || WEXITSTATUS(status)))
						error = "The game stopped. Its log is in " + (logDir() / "games").string() + ".";
					if (selftestFrames)
					{
						if (!error.empty()) throw std::runtime_error("Vulkan selftest failed. See " + (logDir() / "vk-selftest.log").string());
						quitting = true;
					}
				}
				else if (ready && WIFEXITED(status) && WEXITSTATUS(status) == 0) spawn(true);
				else if (error.empty() && phase != "Build cancelled") error = "The preparation job stopped before completing.";
				if (direct && phase == "Build cancelled") quitting = true;
				dirty = true;
			}
		}
	}
};

int main(int argc, char** argv)
{
	signal(SIGTERM, stop); signal(SIGINT, stop); signal(SIGHUP, stop); signal(SIGCONT, wake);
	try
	{
		fs::path executable = fs::canonical("/proc/self/exe");
		fs::path app = executable.parent_path().parent_path(), data = "/data/peanuts", roms = "/data/roms/switch", font, game;
		std::string preview; int selftestFrames = 0; bool pausedPreview = false;
		for (int i = 1; i < argc; i++)
		{
			if (i + 1 >= argc) throw std::runtime_error("Missing command argument.");
			std::string key = argv[i], value = argv[++i];
			if (key == "--app") app = value;
			else if (key == "--data") data = value;
			else if (key == "--roms") roms = value;
			else if (key == "--font") font = value;
			else if (key == "--game") game = value;
			else if (key == "--smoke") preview = value;
			else if (key == "--smoke-menu") { preview = value; pausedPreview = true; }
			else if (key == "--vk-selftest")
			{
				size_t used = 0; selftestFrames = std::stoi(value, &used);
				if (used != value.size() || selftestFrames < 1 || selftestFrames > 600)
					throw std::runtime_error("Vulkan selftest needs 1 to 600 frames.");
			}
			else throw std::runtime_error("Unknown option: " + key);
		}
		if (!preview.empty() && selftestFrames) throw std::runtime_error("A preview cannot run the Vulkan selftest.");
		if (preview.empty() && !selftestFrames && game.empty()) throw std::runtime_error("Select a NUP game from the Nintendo Switch shelf.");
		if (font.empty()) font = app / "fonts/PixelifySans-Regular.ttf";
		App ui(app, data, roms, font, !preview.empty());
		if (!preview.empty() && !game.empty()) ui.previewLoading(game, preview);
		else if (!preview.empty()) ui.snapshot(preview, pausedPreview);
		else if (selftestFrames) ui.vkSelftest(selftestFrames);
		else if (!game.empty()) ui.play(game);
		else ui.run();
	}
	catch (const std::exception& e) { fprintf(stderr, "Peanuts Native: %s\n", e.what()); return 2; }
	return 0;
}
