// SPDX-License-Identifier: GPL-3.0-or-later
#include "ra.h"

/* Switch has no RetroAchievements integration; keep the shared menu's optional card absent. */
int ra_progress(unsigned* unlocked, unsigned* total)
{
	*unlocked = *total = 0;
	return 0;
}
int ra_recent(ra_recent_t* out, int max) { (void)out; (void)max; return 0; }
int ra_popup_take(char* l1, int n1, char* l2, int n2, char* badge, int nb, uint32_t* accent, int* ms)
{
	(void)l1; (void)n1; (void)l2; (void)n2; (void)badge; (void)nb; (void)accent; (void)ms;
	return 0;
}
