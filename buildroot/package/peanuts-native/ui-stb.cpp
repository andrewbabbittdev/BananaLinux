// The image loaders banana-ui's objects call, which its main.cpp (not linked here) otherwise provides.
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#include "stb_image.h"
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"
#include "../rnds/RndsRaster.h"
#include <string>

// A JPEG held in memory (a .nup's icon); empty when it isn't one.
rnds::Bitmap pnDecodeJpeg(const std::string& jpeg)
{
	rnds::Bitmap out;
	int w, h, channels;
	unsigned char* px = stbi_load_from_memory((const unsigned char*)jpeg.data(), (int)jpeg.size(), &w, &h, &channels, 4);
	if (!px) return out;
	out.w = w; out.h = h;
	out.px.assign(px, px + (size_t)w * h * 4);
	stbi_image_free(px);
	return out;
}
