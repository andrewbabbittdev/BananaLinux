#include "library.h"
#include "theme.h"
#include "../rnds/RndsRaster.h"
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <unistd.h>

namespace banana { std::string themedIcon(const std::string&, const std::string& def) { return def; } }
namespace rnds { Bitmap romIcon(const std::string&) { return Bitmap(); } }
extern "C" int stbi_write_png(char const*, int, int, int, const void*, int) { return 0; }
namespace fs = std::filesystem;

static void writeFile(const std::string& path, const std::string& content)
{
	fs::create_directories(fs::path(path).parent_path());
	std::ofstream(path) << content;
}

int main(int argc, char** argv)
{
	std::string root = std::string(argc > 1 ? argv[1] : "/tmp") + "/pico8-art-test-" + std::to_string((long)getpid());
	std::string roms = root + "/roms", data = root + "/data", dir = roms + "/pico-8";
	fs::create_directories(data);
	writeFile(root + "/systems.conf", "[pico-8]\nname = PICO-8\nfolder = pico-8\next = p8 p8.png\n");
	writeFile(dir + "/Cart.P8.PNG", "cart");
	writeFile(dir + "/Covered.p8.png", "cart");
	writeFile(dir + "/media/box/Covered.png", "cover");
	writeFile(dir + "/Text.p8", "text cart");
	setenv("BANANA_RUN", (root + "/run").c_str(), 1);
	banana::Library lib(root + "/systems.conf", roms, data, root + "/assets");
	lib.scan();
	int fails = 0, seen = 0;
	for (int i = 0; i < lib.systemCount(); ++i)
	{
		const auto& shelf = lib.shelf(i);
		if (shelf.def.id != "pico-8") continue;
		for (const auto& game : shelf.games)
		{
			std::string expected;
			if (game.rel == "Cart.P8.PNG") expected = dir + "/Cart.P8.PNG";
			else if (game.rel == "Covered.p8.png") expected = dir + "/media/box/Covered.png";
			else if (game.rel != "Text.p8") continue;
			++seen;
			if (game.box != expected) { fprintf(stderr, "FAIL %s: got '%s', expected '%s'\n", game.rel.c_str(), game.box.c_str(), expected.c_str()); ++fails; }
		}
	}
	if (seen != 3) { fprintf(stderr, "FAIL expected three carts, saw %d\n", seen); ++fails; }

	// A .nup's own icon (record 3 of its package's meta block) is its art; a file without one has none
	auto le = [](std::string& s, size_t at, uint64_t v, int n) { for (int i = 0; i < n; i++) s[at + i] = (char)(v >> (8 * i)); };
	const std::string jpg = "\xff\xd8\xff icon";
	std::string nup(16 + 48 + 64 + 8, 0);	// superblock, table of contents, one package, its meta record's header
	nup.replace(0, 4, "NUP\x01"); le(nup, 8, 16, 8);
	nup.replace(16, 4, "TOC\x01"); le(nup, 20, 1, 4);
	le(nup, 64 + 32, 128, 8); le(nup, 64 + 40, 8 + jpg.size(), 4);
	le(nup, 128, 3, 2); le(nup, 132, jpg.size(), 4);
	nup += jpg;
	writeFile(root + "/switch.conf", "[switch]\nname = Switch\nfolder = switch\next = nup\n");
	writeFile(roms + "/switch/Icon.nup", nup);
	writeFile(roms + "/switch/Short.nup", nup.substr(0, 100));
	banana::Library sw(root + "/switch.conf", roms, data, root + "/assets");
	sw.scan();
	if (sw.gameCount() != 2) { fprintf(stderr, "FAIL expected two .nup games, saw %d\n", sw.gameCount()); ++fails; }
	for (int i = 0; i < sw.gameCount(); ++i)
	{
		auto g = sw.game(i);
		std::string got;
		if (!g.box.empty()) { std::ifstream f(g.box, std::ios::binary); got.assign(std::istreambuf_iterator<char>(f), {}); }
		std::string want = g.title == "Icon" ? jpg : "";
		if (got != want) { fprintf(stderr, "FAIL %s.nup: box '%s'\n", g.title.c_str(), g.box.c_str()); ++fails; }
	}
	fs::remove_all(root);
	if (!fails) fprintf(stderr, "pico8-art-test: all passed\n");
	return fails ? 1 : 0;
}
