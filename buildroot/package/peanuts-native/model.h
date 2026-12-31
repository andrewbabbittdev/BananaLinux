#pragma once
// SPDX-License-Identifier: GPL-3.0-or-later
#include <algorithm>
#include <filesystem>
#include <string>
#include <vector>
#include "../../../ui/rnds/RndsRaster.h"

namespace peanuts
{
	inline bool isNup(const std::filesystem::path& path)
	{
		std::string ext = path.extension().string();
		for (char& c : ext) c = (char)std::tolower((unsigned char)c);
		return ext == ".nup";
	}

	inline std::vector<std::filesystem::path> gamesIn(const std::filesystem::path& root)
	{
		std::vector<std::filesystem::path> games;
		if (!std::filesystem::exists(root)) return games;
		for (const auto& file : std::filesystem::directory_iterator(root))
			if (file.is_regular_file() && isNup(file.path())) games.push_back(file.path());
		std::sort(games.begin(), games.end());
		return games;
	}
}
