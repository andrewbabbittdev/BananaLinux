// SPDX-License-Identifier: GPL-3.0-or-later
// The game text entry on the BananaOS keyboard: limits in characters, accept and give up.
#include "../keyboard.h"
#include "soft.h"
#include <cassert>
#include <cstdio>

using banana::Key;
using banana::Settings;

int main(int argc, char** argv)
{
	assert(argc == 2);
	const std::string root = argv[1];
	banana::SoftBackend screen(640, 640, 480);
	peanuts::GameKeyboard keyboard;
	keyboard.assets = root + "/ui/assets/rnds";
	keyboard.banana = root + "/ui/assets/banana";
	keyboard.data = "/nonexistent";
	bool accepted = false;
	std::string text;

	// START does nothing below the minimum; the maximum counts characters, not bytes
	keyboard.open(&screen, "Game", "Your name?", "é", 2, 3);
	keyboard.view->render();
	assert(!keyboard.done(keyboard.view->press(Key::START), accepted, text));
	for (int i = 0; i < 4; i++) keyboard.view->press(Key::A);
	assert(keyboard.done(keyboard.view->press(Key::START), accepted, text));
	assert(accepted && text == "éqq" && !keyboard.view);

	// B deletes a whole character, and gives up on an empty field
	keyboard.open(&screen, "Game", "Your name?", "é", 0, 12);
	assert(!keyboard.done(keyboard.view->press(Key::B), accepted, text));
	assert(keyboard.done(keyboard.view->press(Key::B), accepted, text));
	assert(!accepted && text.empty());

	// SELECT gives up with text typed; a tap on the Done chip's key row accepts it
	keyboard.open(&screen, "Game", "Your name?", "Ash", 1, 12);
	assert(keyboard.done(keyboard.view->press(Key::SELECT), accepted, text) && !accepted);
	keyboard.open(&screen, "Game", "Your name?", "Ash", 1, 12);
	keyboard.view->render();
	assert(!keyboard.done(keyboard.view->touch(560, 373, true), accepted, text));
	assert(keyboard.done(keyboard.view->touch(560, 373, false), accepted, text) && accepted && text == "Ash");
	puts("keyboard-test: passed");
}
