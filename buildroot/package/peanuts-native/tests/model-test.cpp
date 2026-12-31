// SPDX-License-Identifier: GPL-3.0-or-later
#include "../model.h"
#include <cassert>
#include <cstdio>

int main()
{
	assert(peanuts::isNup("Pokemon.NUP"));
	assert(!peanuts::isNup("Pokemon.nup.zip"));
	puts("model-test: passed");
}
