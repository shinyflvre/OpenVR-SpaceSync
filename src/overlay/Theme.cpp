// SPDX-License-Identifier: AGPL-3.0-only
// Added by Shinyflvres, 2026-08-23. Part of SpaceSync, a modified version of OpenVR-SpaceOverride by Nyabsi (AGPL-3.0). See NOTICE.md

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#else
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#include "Theme.h"
#include "EmbeddedFiles.h"
#include "Localization.h"

#include <imgui_internal.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace ui
{
	Palette P;
	Fonts F;

	namespace
	{
		constexpr float Pi = 3.14159265f;
		constexpr float TextHeight = 1.366f, TextAscent = 1.066f;
		constexpr float MonoHeight = 1.32f, MonoAscent = 1.02f;
		constexpr float Descent = 0.3f;

		float displayScale = 1.0f;
		float contentScale = 1.0f;
		bool srgb = false;
		Fonts usualFonts, chineseFonts;
		ImVec2 view(1280.0f, 800.0f);
		float opacity = 1.0f;
		std::vector<float> opacities;

		float Clamp(float v, float least, float most) { return std::min(most, std::max(least, v)); }

		float ToLinear(float c)
		{
			return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
		}

		struct Bytes
		{
			const unsigned char* data = nullptr;
			size_t size = 0;
		};

		Bytes MapFile(const char* path)
		{
			Bytes bytes;
#ifdef _WIN32
			HANDLE file = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
			if (file == INVALID_HANDLE_VALUE)
				return bytes;
			LARGE_INTEGER size = {};
			HANDLE mapping = GetFileSizeEx(file, &size) && size.QuadPart > 0 ? CreateFileMappingA(file, nullptr, PAGE_READONLY, 0, 0, nullptr) : nullptr;
			CloseHandle(file);
			if (!mapping)
				return bytes;
			bytes.data = static_cast<const unsigned char*>(MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0));
			CloseHandle(mapping);
			bytes.size = bytes.data ? static_cast<size_t>(size.QuadPart) : 0;
#else
			const int file = open(path, O_RDONLY);
			if (file < 0)
				return bytes;
			struct stat info = {};
			if (fstat(file, &info) == 0 && info.st_size > 0)
			{
				void* data = mmap(nullptr, static_cast<size_t>(info.st_size), PROT_READ, MAP_PRIVATE, file, 0);
				if (data != MAP_FAILED)
				{
					bytes.data = static_cast<const unsigned char*>(data);
					bytes.size = static_cast<size_t>(info.st_size);
				}
			}
			close(file);
#endif
			return bytes;
		}

		float HeightPerEm(const Bytes& file)
		{
			auto u16 = [&](size_t at) { return at + 2 <= file.size ? file.data[at] << 8 | file.data[at + 1] : 0; };
			auto u32 = [&](size_t at) { return static_cast<size_t>(u16(at)) << 16 | static_cast<size_t>(u16(at + 2)); };
			if (file.size < 16)
				return 0.0f;
			const size_t font = std::memcmp(file.data, "ttcf", 4) == 0 ? u32(12) : 0;
			size_t head = 0, hhea = 0;
			for (int i = 0; i < u16(font + 4); i++)
			{
				const size_t entry = font + 12 + 16 * static_cast<size_t>(i);
				if (entry + 16 > file.size)
					break;
				if (std::memcmp(file.data + entry, "head", 4) == 0)
					head = u32(entry + 8);
				if (std::memcmp(file.data + entry, "hhea", 4) == 0)
					hhea = u32(entry + 8);
			}
			const int units = head ? u16(head + 18) : 0;
			if (!hhea || units <= 0)
				return 0.0f;
			return static_cast<float>(static_cast<short>(u16(hhea + 4)) - static_cast<short>(u16(hhea + 6))) / static_cast<float>(units);
		}

		struct Extra
		{
			Bytes file;
			float height = 0.0f;
		};

		Extra FirstFont(std::initializer_list<const char*> paths)
		{
			for (const char* path : paths)
			{
				Extra extra;
				extra.file = MapFile(path);
				extra.height = HeightPerEm(extra.file);
				if (extra.height > 0.0f)
					return extra;
			}
			return {};
		}

		struct Face
		{
			ImFontBaked* baked;
			float scale;
		};

		Face FaceOf(const Type& type)
		{
			const float size = ImGuiSize(type);
			const float whole = std::max(1.0f, std::floor(size + 0.5f));
			const float density = size / whole;
			return { type.font->GetFontBaked(whole, density), density };
		}

		const char* Next(const char* p, const char* end, unsigned int& c)
		{
			c = static_cast<unsigned char>(*p);
			return c < 0x80 ? p + 1 : p + std::max(1, ImTextCharFromUtf8(&c, p, end));
		}

		float Measure(const Type& type, const Face& face, const char* p, const char* end)
		{
			float width = 0.0f;
			while (p < end)
			{
				unsigned int c = 0;
				p = Next(p, end, c);
				width += face.baked->GetCharAdvance(static_cast<ImWchar>(c)) * face.scale + type.spacing;
			}
			return width;
		}

		void PutLine(ImDrawList* dl, const Type& type, const Face& face, float x, float top, ImU32 col, const char* p, const char* end)
		{
			const bool mono = type.font == F.mono;
			const float ascent = std::floor((mono ? MonoAscent : TextAscent) * type.em + 0.5f);
			const float descent = std::floor(Descent * type.em + 0.5f);
			const float baseline = std::floor(top + (type.line - ascent - descent) * 0.5f + ascent + 0.5f);
			if (baseline + descent < dl->GetClipRectMin().y || baseline - ascent > dl->GetClipRectMax().y)
				return;
			const float y = baseline - std::floor(face.baked->Ascent + 0.5f) * face.scale;
			while (p < end)
			{
				unsigned int c = 0;
				p = Next(p, end, c);
				const ImFontGlyph* glyph = face.baked->FindGlyph(static_cast<ImWchar>(c));
				if (!glyph)
					continue;
				const float advance = glyph->AdvanceX * face.scale + type.spacing;
				if (glyph->Visible)
				{
					dl->PrimReserve(6, 4);
					dl->PrimRectUV(ImVec2(x + glyph->X0 * face.scale, y + glyph->Y0 * face.scale), ImVec2(x + glyph->X1 * face.scale, y + glyph->Y1 * face.scale),
						ImVec2(glyph->U0, glyph->V0), ImVec2(glyph->U1, glyph->V1), col);
				}
				x += advance;
			}
		}

		bool Ideograph(unsigned int c) { return c >= 0x2E80 && !(c >= 0xAC00 && c <= 0xD7AF); }

		bool In(unsigned int c, std::initializer_list<unsigned int> set)
		{
			return std::find(set.begin(), set.end(), c) != set.end();
		}

		bool StaysWithPrevious(unsigned int c)
		{
			return In(c, { 0x3001, 0x3002, 0xFF0C, 0xFF0E, 0xFF1A, 0xFF1B, 0xFF01, 0xFF1F, 0xFF09, 0x300D, 0x300F, 0x3011, 0x3009, 0x300B, 0x201D, 0x2019, 0x30FC, 0x30FB, 0x2026,
				0x3041, 0x3043, 0x3045, 0x3047, 0x3049, 0x3063, 0x3083, 0x3085, 0x3087, 0x30A1, 0x30A3, 0x30A5, 0x30A7, 0x30A9, 0x30C3, 0x30E3, 0x30E5, 0x30E7,
				'%', ',', '.', ')', ':', ';', '!', '?' });
		}

		bool StaysWithNext(unsigned int c)
		{
			return In(c, { 0xFF08, 0x300C, 0x300E, 0x3010, 0x3008, 0x300A, 0x201C, 0x2018, '(' });
		}

		bool Letter(unsigned int c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }

		bool BreaksBetween(unsigned int before, unsigned int previous, unsigned int c)
		{
			if (previous == ' ')
				return c != ' ';
			if (c == ' ')
				return false;
			if (previous == '-' || previous == '/')
				return Letter(before) && Letter(c);
			return (Ideograph(c) || Ideograph(previous)) && !StaysWithPrevious(c) && !StaysWithNext(previous);
		}

		Block Fill(const Type& type, const Face& face, const char* text, const char* end, float width)
		{
			struct Spot { const char* at = nullptr; float used = 0.0f; };
			Block block;
			const char* start = text;
			float used = 0.0f, visible = 0.0f;
			Spot spot;
			unsigned int before = 0, previous = 0;

			auto close = [&](const char* to, float lineWidth)
			{
				const char* last = to;
				while (last > start && last[-1] == ' ')
					last--;
				block.lines.emplace_back(start, last);
				block.width = std::max(block.width, lineWidth);
			};

			for (const char* p = text; p < end;)
			{
				unsigned int c = 0;
				const char* next = Next(p, end, c);
				if (c == '\n')
				{
					close(p, visible);
					start = next;
					used = visible = 0.0f;
					spot = {};
					before = previous = 0;
					p = next;
					continue;
				}
				const float advance = face.baked->GetCharAdvance(static_cast<ImWchar>(c)) * face.scale + type.spacing;
				if (previous && BreaksBetween(before, previous, c))
				{
					spot.at = p;
					spot.used = used;
				}
				if (c != ' ' && used + advance > width + 0.01f && p > start)
				{
					if (spot.at)
					{
						float gap = 0.0f;
						for (const char* back = spot.at; back > start && back[-1] == ' '; back--)
							gap += face.baked->GetCharAdvance(' ') * face.scale + type.spacing;
						close(spot.at, spot.used - gap);
						start = spot.at;
						used -= spot.used;
					}
					else
					{
						close(p, used);
						start = p;
						used = 0.0f;
					}
					spot = {};
				}
				used += advance;
				if (c != ' ')
					visible = used;
				before = previous;
				previous = c;
				p = next;
			}
			close(end, visible);
			block.height = type.line * static_cast<float>(block.lines.size());
			return block;
		}

		float Along(ImVec2 p, ImVec2 a, ImVec2 b, float degrees)
		{
			const float angle = degrees * Pi / 180.0f;
			const ImVec2 dir(std::sin(angle), -std::cos(angle));
			const float length = std::fabs((b.x - a.x) * dir.x) + std::fabs((b.y - a.y) * dir.y);
			return 0.5f + ((p.x - (a.x + b.x) * 0.5f) * dir.x + (p.y - (a.y + b.y) * 0.5f) * dir.y) / std::max(length, 0.001f);
		}

		unsigned At(const Stop* stops, size_t count, float t)
		{
			if (t <= stops[0].at)
				return stops[0].rgb;
			for (size_t i = 1; i < count; i++)
				if (t <= stops[i].at)
					return Mix(stops[i - 1].rgb, stops[i].rgb, (t - stops[i - 1].at) / std::max(stops[i].at - stops[i - 1].at, 0.0001f));
			return stops[count - 1].rgb;
		}

		std::vector<ImVec2> Rounded(ImDrawList* dl, ImVec2 a, ImVec2 b, float radius)
		{
			dl->PathClear();
			dl->PathRect(a, b, radius);
			std::vector<ImVec2> points(dl->_Path.begin(), dl->_Path.end());
			dl->PathClear();
			return points;
		}

		void Curve(std::vector<ImVec2>& line, ImVec2 b, ImVec2 c, ImVec2 d)
		{
			const ImVec2 a = line.back();
			for (int i = 1; i <= 14; i++)
			{
				const float t = static_cast<float>(i) / 14.0f, u = 1.0f - t;
				const float ka = u * u * u, kb = 3.0f * u * u * t, kc = 3.0f * u * t * t, kd = t * t * t;
				line.emplace_back(ka * a.x + kb * b.x + kc * c.x + kd * d.x, ka * a.y + kb * b.y + kc * c.y + kd * d.y);
			}
		}

		struct Figure
		{
			std::vector<ImVec2> points;
			bool closed = false;
		};

		std::vector<Figure> Trace(const char* spec)
		{
			std::vector<Figure> figures;
			char command = 0;
			ImVec2 handle;
			const char* p = spec;
			auto number = [&]
			{
				char* end = nullptr;
				const float v = std::strtof(p, &end);
				p = end == p ? p + 1 : end;
				return v;
			};
			auto point = [&]
			{
				const float x = number(), y = number();
				return ImVec2(x, y);
			};
			while (true)
			{
				while (*p == ' ' || *p == ',')
					p++;
				if (!*p)
					break;
				if (Letter(static_cast<unsigned char>(*p)))
					command = *p++;
				if (command == 'Z')
				{
					figures.back().closed = true;
					continue;
				}
				if (command == 'M')
				{
					figures.emplace_back();
					figures.back().points.push_back(point());
					command = 'L';
					continue;
				}
				std::vector<ImVec2>& line = figures.back().points;
				const ImVec2 from = line.back();
				switch (command)
				{
				case 'L':
					line.push_back(point());
					break;
				case 'H':
					line.emplace_back(number(), from.y);
					break;
				case 'V':
					line.emplace_back(from.x, number());
					break;
				case 'Q':
				{
					const ImVec2 q = point(), to = point();
					Curve(line, ImVec2(from.x + (q.x - from.x) * 2.0f / 3.0f, from.y + (q.y - from.y) * 2.0f / 3.0f), ImVec2(to.x + (q.x - to.x) * 2.0f / 3.0f, to.y + (q.y - to.y) * 2.0f / 3.0f), to);
					break;
				}
				case 'C':
				{
					const ImVec2 b = point();
					handle = point();
					Curve(line, b, handle, point());
					break;
				}
				case 'S':
				{
					const ImVec2 b(2.0f * from.x - handle.x, 2.0f * from.y - handle.y);
					handle = point();
					Curve(line, b, handle, point());
					break;
				}
				default:
					return figures;
				}
			}
			return figures;
		}
	}

	void SetContentScale(float scale) { contentScale = scale > 0.0f ? scale : 1.0f; }
	void SetView(ImVec2 size)
	{
		view = size;
		F = loc::Current() == loc::Lang::Chinese ? chineseFonts : usualFonts;
	}

	float S() { return displayScale * contentScale; }
	float px(float css) { return css * S(); }
	float rem(float amount) { return amount * Clamp(10.0f + 0.0038f * view.x / displayScale, 14.0f, 22.0f) * S(); }
	float vw(float percent, float least, float most) { return Clamp(view.x / displayScale * percent * 0.01f, least, most) * S(); }
	float vh(float percent, float least, float most) { return Clamp(view.y / displayScale * percent * 0.01f, least, most) * S(); }
	float cq(float percent, float least, float most) { return Clamp(Container() * percent * 0.01f, least, most) * S(); }
	float Container() { return view.x / S(); }
	float Gutter() { return vw(2.4f, 16.0f, 48.0f); }
	float Space() { return vw(1.35f, 14.0f, 30.0f); }
	float Radius() { return vw(1.45f, 16.0f, 32.0f); }
	float Hair() { return std::max(1.0f, std::floor(S())); }
	float Snap(float v) { return std::floor(v + 0.5f); }

	ImVec4 ColV(unsigned rgb, float alpha)
	{
		float r = static_cast<float>(rgb >> 16 & 0xff) / 255.0f;
		float g = static_cast<float>(rgb >> 8 & 0xff) / 255.0f;
		float b = static_cast<float>(rgb & 0xff) / 255.0f;
		if (srgb)
		{
			r = ToLinear(r);
			g = ToLinear(g);
			b = ToLinear(b);
		}
		return ImVec4(r, g, b, alpha * opacity);
	}

	ImU32 Col(unsigned rgb, float alpha)
	{
		return ImGui::ColorConvertFloat4ToU32(ColV(rgb, alpha));
	}

	unsigned Mix(unsigned a, unsigned b, float t)
	{
		unsigned mixed = 0;
		for (int shift = 0; shift <= 16; shift += 8)
		{
			const float x = static_cast<float>(a >> shift & 0xff), y = static_cast<float>(b >> shift & 0xff);
			mixed |= static_cast<unsigned>(Clamp(x + (y - x) * t, 0.0f, 255.0f) + 0.5f) << shift;
		}
		return mixed;
	}

	void PushOpacity(float amount)
	{
		opacities.push_back(opacity);
		opacity *= amount;
	}

	void PopOpacity()
	{
		opacity = opacities.back();
		opacities.pop_back();
	}

	void Init(float scale, bool srgbFramebuffer)
	{
		displayScale = scale > 0.0f ? scale : 1.0f;
		srgb = srgbFramebuffer;

		ImGuiIO& io = ImGui::GetIO();
		const float base = 20.0f;

#ifdef _WIN32
		const std::vector<Extra> normal = {
			FirstFont({ "C:\\Windows\\Fonts\\YuGothM.ttc", "C:\\Windows\\Fonts\\YuGothR.ttc", "C:\\Windows\\Fonts\\meiryo.ttc" }),
			FirstFont({ "C:\\Windows\\Fonts\\msyh.ttc", "C:\\Windows\\Fonts\\msyhl.ttc", "C:\\Windows\\Fonts\\simhei.ttf" }),
			FirstFont({ "C:\\Windows\\Fonts\\malgun.ttf", "C:\\Windows\\Fonts\\malgunsl.ttf" }),
		};
		const std::vector<Extra> heavy = {
			FirstFont({ "C:\\Windows\\Fonts\\YuGothB.ttc", "C:\\Windows\\Fonts\\meiryob.ttc" }),
			FirstFont({ "C:\\Windows\\Fonts\\msyhbd.ttc" }),
			FirstFont({ "C:\\Windows\\Fonts\\malgunbd.ttf" }),
		};
#else
		const std::vector<Extra> normal = {
			FirstFont({
				"/run/host/fonts/noto-cjk/NotoSansCJK-Regular.ttc", "/usr/share/fonts/noto-cjk/NotoSansCJK-Regular.ttc",
				"/run/host/fonts/opentype/noto/NotoSansCJK-Regular.ttc", "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc",
				"/run/host/fonts/google-noto-sans-cjk-fonts/NotoSansCJK-Regular.ttc", "/usr/share/fonts/google-noto-sans-cjk-fonts/NotoSansCJK-Regular.ttc" }),
		};
		const std::vector<Extra> heavy = {
			FirstFont({
				"/run/host/fonts/noto-cjk/NotoSansCJK-Bold.ttc", "/usr/share/fonts/noto-cjk/NotoSansCJK-Bold.ttc",
				"/run/host/fonts/opentype/noto/NotoSansCJK-Bold.ttc", "/usr/share/fonts/opentype/noto/NotoSansCJK-Bold.ttc",
				"/run/host/fonts/google-noto-sans-cjk-fonts/NotoSansCJK-Bold.ttc", "/usr/share/fonts/google-noto-sans-cjk-fonts/NotoSansCJK-Bold.ttc" }),
		};
#endif

		auto add = [&](const void* data, int size, float height, bool bold, bool chineseFirst)
		{
			ImFontConfig own;
			own.PixelSnapH = false;
			own.OversampleH = 2;
			own.OversampleV = 1;
			own.RasterizerMultiply = 1.3f;
			ImFont* font = io.Fonts->AddFontFromMemoryCompressedTTF(data, size, base, &own);
			for (size_t n = 0; n < normal.size(); n++)
			{
				const size_t i = chineseFirst && normal.size() > 1 && n < 2 ? 1 - n : n;
				const Extra& extra = bold && heavy[i].height > 0.0f ? heavy[i] : normal[i];
				if (extra.height <= 0.0f)
					continue;
				ImFontConfig merged = own;
				merged.MergeMode = true;
				merged.FontDataOwnedByAtlas = false;
				io.Fonts->AddFontFromMemoryTTF(const_cast<unsigned char*>(extra.file.data), static_cast<int>(extra.file.size), base * extra.height / height, &merged);
			}
			return font;
		};

		for (const bool chineseFirst : { false, true })
		{
			Fonts& set = chineseFirst ? chineseFonts : usualFonts;
			set.medium = add(Manrope500_compressed_data, static_cast<int>(Manrope500_compressed_size), TextHeight, false, chineseFirst);
			set.semibold = add(Manrope600_compressed_data, static_cast<int>(Manrope600_compressed_size), TextHeight, true, chineseFirst);
			set.bold = add(Manrope700_compressed_data, static_cast<int>(Manrope700_compressed_size), TextHeight, true, chineseFirst);
			set.mono = add(JetBrainsMono500_compressed_data, static_cast<int>(JetBrainsMono500_compressed_size), MonoHeight, false, chineseFirst);
		}
		F = usualFonts;
		io.FontDefault = F.medium;

		ImGuiStyle& style = ImGui::GetStyle();
		style = ImGuiStyle();
		style.WindowPadding = ImVec2(0.0f, 0.0f);
		style.WindowBorderSize = 0.0f;
		style.ItemSpacing = ImVec2(0.0f, 0.0f);
		style.ItemInnerSpacing = ImVec2(0.0f, 0.0f);
		style.ScrollbarPadding = 2.0f;
		style.ScrollbarRounding = 99.0f;
		style.CircleTessellationMaxError = 0.1f;
		style.FontSizeBase = base;

		ImVec4* c = style.Colors;
		c[ImGuiCol_Text] = ColV(P.ink);
		c[ImGuiCol_TextDisabled] = ColV(P.dim);
		c[ImGuiCol_TextSelectedBg] = ColV(P.violet, 0.35f);
		c[ImGuiCol_WindowBg] = ColV(P.page);
		c[ImGuiCol_ChildBg] = ColV(P.page, 0.0f);
		c[ImGuiCol_PopupBg] = ColV(P.modal);
		c[ImGuiCol_Border] = ColV(P.modalEdge);
		c[ImGuiCol_BorderShadow] = ImVec4(0, 0, 0, 0);
		c[ImGuiCol_FrameBg] = ColV(P.field);
		c[ImGuiCol_FrameBgHovered] = ColV(P.field);
		c[ImGuiCol_FrameBgActive] = ColV(P.field);
		c[ImGuiCol_ScrollbarBg] = ColV(P.page, 0.0f);
		c[ImGuiCol_ScrollbarGrab] = ColV(P.scroll);
		c[ImGuiCol_ScrollbarGrabHovered] = ColV(P.radio);
		c[ImGuiCol_ScrollbarGrabActive] = ColV(P.radio);
		c[ImGuiCol_ModalWindowDimBg] = ColV(P.backdrop, 0.66f);
		c[ImGuiCol_NavCursor] = ColV(P.violet, 0.0f);
	}

	Type Sized(ImFont* font, float em, float spacing, float line)
	{
		return { font, em, spacing * em, line * em };
	}

	Type Text(ImFont* font, float amount, float spacing, float line)
	{
		return Sized(font, rem(amount), spacing, line);
	}

	Type Body() { return Text(F.medium, 1.0f); }
	Type Strong() { return Text(F.bold, 1.0f, -0.02f); }
	Type Small() { return Text(F.medium, 0.92f, 0.0f, 1.55f); }
	Type Heading() { return Text(F.bold, 1.22f, -0.02f); }
	Type Mono(float amount) { return Text(F.mono, amount, 0.0f, 1.32f); }

	float ImGuiSize(const Type& type)
	{
		return std::max(4.0f, std::floor(type.em * (type.font == F.mono ? MonoHeight : TextHeight) * 8.0f + 0.5f) / 8.0f);
	}

	float Width(const Type& type, const char* text)
	{
		text = loc::tr(text);
		return Measure(type, FaceOf(type), text, text + std::strlen(text));
	}

	Block Wrap(const Type& type, const char* text, float width, bool balance)
	{
		text = loc::tr(text);
		const char* end = text + std::strlen(text);
		if (text == end)
			return {};
		const Face face = FaceOf(type);
		Block block = Fill(type, face, text, end, width);
		if (balance && block.lines.size() > 1)
		{
			float least = width / static_cast<float>(block.lines.size() + 1), most = width;
			for (int i = 0; i < 10; i++)
			{
				const float middle = (least + most) * 0.5f;
				const Block tighter = Fill(type, face, text, end, middle);
				if (tighter.lines.size() > block.lines.size())
					least = middle;
				else
				{
					most = middle;
					if (tighter.lines.size() == block.lines.size())
						block = tighter;
				}
			}
		}
		return block;
	}

	std::string Shorten(const Type& type, const char* text, float width)
	{
		text = loc::tr(text);
		const char* end = text + std::strlen(text);
		const Face face = FaceOf(type);
		if (Measure(type, face, text, end) <= width)
			return text;
		const char* dots = "...";
		float used = Measure(type, face, dots, dots + 3);
		const char* p = text;
		while (p < end)
		{
			unsigned int c = 0;
			const char* next = Next(p, end, c);
			used += Measure(type, face, p, next);
			if (used > width)
				break;
			p = next;
		}
		return std::string(text, p) + dots;
	}

	void Put(ImDrawList* dl, const Type& type, ImVec2 pos, unsigned rgb, const char* text)
	{
		text = loc::tr(text);
		PutLine(dl, type, FaceOf(type), pos.x, pos.y, Col(rgb), text, text + std::strlen(text));
	}

	void Put(ImDrawList* dl, const Type& type, ImVec2 pos, unsigned rgb, const Block& block)
	{
		const Face face = FaceOf(type);
		const ImU32 col = Col(rgb);
		for (const std::string& line : block.lines)
		{
			PutLine(dl, type, face, pos.x, pos.y, col, line.data(), line.data() + line.size());
			pos.y += type.line;
		}
	}

	void PutCentered(ImDrawList* dl, const Type& type, ImVec2 top, unsigned rgb, const Block& block)
	{
		const Face face = FaceOf(type);
		const ImU32 col = Col(rgb);
		for (const std::string& line : block.lines)
		{
			const char* end = line.data() + line.size();
			PutLine(dl, type, face, top.x - Measure(type, face, line.data(), end) * 0.5f, top.y, col, line.data(), end);
			top.y += type.line;
		}
	}

	Affine Affine::moved(float mx, float my) const
	{
		Affine r = *this;
		r.x = a * mx + c * my + x;
		r.y = b * mx + d * my + y;
		return r;
	}

	Affine Affine::scaled(float sx, float sy) const
	{
		return { a * sx, b * sx, c * sy, d * sy, x, y };
	}

	Affine Affine::turned(float radians) const
	{
		const float s = std::sin(radians), k = std::cos(radians);
		return { a * k + c * s, b * k + d * s, c * k - a * s, d * k - b * s, x, y };
	}

	void Box(ImDrawList* dl, ImVec2 a, ImVec2 b, unsigned fill, unsigned border, float radius, float fillAlpha)
	{
		a = ImVec2(Snap(a.x), Snap(a.y));
		b = ImVec2(Snap(b.x), Snap(b.y));
		if (fill != None)
			dl->AddRectFilled(a, b, Col(fill, fillAlpha), radius);
		if (border == None)
			return;
		const float t = Hair(), in = (t - 1.0f) * 0.5f;
		dl->AddRect(ImVec2(a.x + in, a.y + in), ImVec2(b.x - in, b.y - in), Col(border), radius, 0, t);
	}

	void GradientBox(ImDrawList* dl, ImVec2 a, ImVec2 b, float radius, float degrees, std::initializer_list<Stop> stops)
	{
		struct Corner { ImVec2 p; float t; };
		std::vector<Corner> shape;
		for (const ImVec2& p : Rounded(dl, a, b, radius))
			shape.push_back({ p, Along(p, a, b, degrees) });

		auto cut = [](const std::vector<Corner>& in, float at, float side)
		{
			std::vector<Corner> out;
			for (size_t i = 0; i < in.size(); i++)
			{
				const Corner& p = in[i];
				const Corner& q = in[(i + 1) % in.size()];
				const float dp = (p.t - at) * side, dq = (q.t - at) * side;
				if (dp >= 0.0f)
					out.push_back(p);
				if ((dp > 0.0f && dq < 0.0f) || (dp < 0.0f && dq > 0.0f))
				{
					const float k = dp / (dp - dq);
					out.push_back({ ImVec2(p.p.x + (q.p.x - p.p.x) * k, p.p.y + (q.p.y - p.p.y) * k), at });
				}
			}
			return out;
		};

		const ImVec2 uv = dl->_Data->TexUvWhitePixel;
		for (size_t band = 0; band <= stops.size(); band++)
		{
			std::vector<Corner> part = shape;
			if (band > 0)
				part = cut(part, stops.begin()[band - 1].at, 1.0f);
			if (band < stops.size())
				part = cut(part, stops.begin()[band].at, -1.0f);
			const int n = static_cast<int>(part.size());
			if (n < 3)
				continue;
			dl->PrimReserve((n - 2) * 3, n);
			const ImDrawIdx first = static_cast<ImDrawIdx>(dl->_VtxCurrentIdx);
			for (int i = 2; i < n; i++)
			{
				dl->PrimWriteIdx(first);
				dl->PrimWriteIdx(static_cast<ImDrawIdx>(first + i - 1));
				dl->PrimWriteIdx(static_cast<ImDrawIdx>(first + i));
			}
			for (const Corner& corner : part)
				dl->PrimWriteVtx(corner.p, uv, Col(At(stops.begin(), stops.size(), corner.t)));
		}
	}

	void Stroke(ImDrawList* dl, const std::vector<ImVec2>& line, ImU32 col, float width, bool closed, bool round)
	{
		if (line.size() < 2)
			return;
		dl->AddPolyline(line.data(), static_cast<int>(line.size()), col, closed ? ImDrawFlags_Closed : 0, width);
		if (closed || !round)
			return;
		dl->AddCircleFilled(line.front(), width * 0.5f, col);
		dl->AddCircleFilled(line.back(), width * 0.5f, col);
	}

	void Path(ImDrawList* dl, const char* spec, const Affine& at, ImU32 fill, ImU32 stroke, float width)
	{
		for (Figure& figure : Trace(spec))
		{
			for (ImVec2& p : figure.points)
				p = at(p);
			const ImVec2 first = figure.points.front(), last = figure.points.back();
			if (figure.closed && std::fabs(first.x - last.x) + std::fabs(first.y - last.y) < 0.01f)
				figure.points.pop_back();
			if (fill & IM_COL32_A_MASK)
				dl->AddConcavePolyFilled(figure.points.data(), static_cast<int>(figure.points.size()), fill);
			if (stroke & IM_COL32_A_MASK)
				Stroke(dl, figure.points, stroke, width, figure.closed);
		}
	}

	void Logo(ImDrawList* dl, ImVec2 pos, float width)
	{
		static const Stop brand[3] = { { 0.0f, 0xff979d }, { 0.5f, 0xc186c4 }, { 1.0f, 0x7947ec } };
		const float scale = width / 88.0f;
		const Affine at = Affine().moved(pos.x, pos.y).scaled(scale, scale).moved(-10.0f, -29.0f);
		const int first = dl->VtxBuffer.Size;
		const ImU32 col = Col(P.white);

		Path(dl, "M54 33H42C24 33 14 43.5 14 57C14 68 21.7 75 32 75C42 75 46 65 54 65S66 75 76 75C86.3 75 94 68 94 57C94 43.5 84 33 66 33Z", at, 0, col, 5.6f * scale);
		Path(dl, "M26.5 52 37.5 43.4M26 62.7 48 45.4", at, 0, col, 5.1f * scale);
		for (int i = 0; i < 2; i++)
		{
			const Affine half = i == 0 ? at : at.moved(75.0f, 54.0f).turned(Pi).moved(-75.0f, -54.0f);
			std::vector<ImVec2> arc;
			for (int k = 0; k <= 16; k++)
			{
				const float angle = (-22.65f - 108.55f * static_cast<float>(k) / 16.0f) * Pi / 180.0f;
				arc.push_back(half(ImVec2(74.956f + 9.8f * std::cos(angle), 53.974f + 9.8f * std::sin(angle))));
			}
			Stroke(dl, arc, col, 4.3f * scale);
			Path(dl, "M65.1 41.6Q65.1 40.3 66.1 41.1L75 50Q75.8 51 74.4 51H66.7Q65.1 51 65.1 49.4Z", half, col, 0, 0.0f);
		}

		const ImVec2 from = at(ImVec2(20.0f, 76.0f)), to = at(ImVec2(88.0f, 31.0f));
		const ImVec2 dir(to.x - from.x, to.y - from.y);
		const float length = dir.x * dir.x + dir.y * dir.y;
		for (int i = first; i < dl->VtxBuffer.Size; i++)
		{
			ImDrawVert& v = dl->VtxBuffer[i];
			const float t = ((v.pos.x - from.x) * dir.x + (v.pos.y - from.y) * dir.y) / length;
			v.col = (v.col & IM_COL32_A_MASK) | (Col(At(brand, 3, t)) & ~IM_COL32_A_MASK);
		}
	}

	void Chevron(ImDrawList* dl, ImVec2 c, ImU32 col, bool up)
	{
		const float s = px(4.6f), k = up ? -1.0f : 1.0f;
		const ImVec2 line[3] = { ImVec2(c.x - s, c.y - s * 0.5f * k), ImVec2(c.x, c.y + s * 0.5f * k), ImVec2(c.x + s, c.y - s * 0.5f * k) };
		dl->AddPolyline(line, 3, col, 0, std::max(1.0f, px(1.1f)));
	}

	void Contours(ImDrawList* dl, ImVec2 a, ImVec2 b, float radius)
	{
		const float w = b.x - a.x, h = b.y - a.y;
		const float halfW = 0.46f * w, halfH = 0.725f * h;
		const Affine middle = Affine().moved(a.x + 0.91f * w, a.y + 0.605f * h);
		const float border = std::max(1.0f, std::floor(px(1.4f)));

		auto inside = [&](ImVec2 p)
		{
			const float dx = std::max(std::max(a.x + radius - p.x, p.x - (b.x - radius)), 0.0f);
			const float dy = std::max(std::max(a.y + radius - p.y, p.y - (b.y - radius)), 0.0f);
			return p.x >= a.x && p.x <= b.x && p.y >= a.y && p.y <= b.y && dx * dx + dy * dy <= radius * radius;
		};

		const float shrink = 1.0f / 1.04f;
		const float corners[4] = { 0.49f * shrink, 0.51f * shrink, 0.45f * shrink, 0.55f * shrink };
		std::vector<ImVec2> outline;
		for (int corner = 0; corner < 4; corner++)
		{
			const float rx = corners[corner] * 2.0f * halfW, ry = corners[corner] * 2.0f * halfH;
			const float cx = corner == 0 || corner == 3 ? -halfW + rx : halfW - rx;
			const float cy = corner < 2 ? -halfH + ry : halfH - ry;
			for (int k = 0; k <= 32; k++)
			{
				const float angle = Pi + (static_cast<float>(corner) + static_cast<float>(k) / 32.0f) * Pi * 0.5f;
				outline.emplace_back(cx + rx * std::cos(angle), cy + ry * std::sin(angle));
			}
		}

		for (int n = 0; n < 23; n++)
		{
			const float k = static_cast<float>(n), scale = 1.0f - k * 0.026f;
			const Affine at = middle.turned((k * 3.0f - 45.0f) * Pi / 180.0f).moved(k * 0.016f * 2.0f * halfW, 0.0f).scaled(scale, scale);
			const float width = border * scale;
			const unsigned tone = Mix(0xaa89fa, 0xffa19d, k * 0.04f);
			const float strength = 0.66f * std::min(1.0f, width);
			const int first = dl->VtxBuffer.Size;

			std::vector<ImVec2> run;
			auto flush = [&]
			{
				Stroke(dl, run, Col(tone), std::max(1.0f, width), false, false);
				run.clear();
			};
			ImVec2 previous = at(outline.back());
			bool was = inside(previous);
			for (const ImVec2& corner : outline)
			{
				const ImVec2 p = at(corner);
				const bool is = inside(p);
				if (is != was)
				{
					ImVec2 in = is ? p : previous, out = is ? previous : p;
					for (int i = 0; i < 8; i++)
					{
						const ImVec2 half((in.x + out.x) * 0.5f, (in.y + out.y) * 0.5f);
						(inside(half) ? in : out) = half;
					}
					run.push_back(in);
				}
				if (is)
					run.push_back(p);
				else if (!run.empty())
					flush();
				previous = p;
				was = is;
			}
			if (!run.empty())
				flush();

			for (int i = first; i < dl->VtxBuffer.Size; i++)
			{
				ImDrawVert& v = dl->VtxBuffer[i];
				const float t = Along(v.pos, a, b, 100.0f);
				const float mask = t < 0.46f ? Clamp((t - 0.11f) / 0.35f, 0.0f, 1.0f) * 0.133f : 0.133f + Clamp((t - 0.46f) / 0.44f, 0.0f, 1.0f) * 0.867f;
				const float alpha = static_cast<float>(v.col >> IM_COL32_A_SHIFT & 0xff) * strength * mask;
				v.col = (v.col & ~IM_COL32_A_MASK) | static_cast<ImU32>(alpha + 0.5f) << IM_COL32_A_SHIFT;
			}
		}
	}
}
