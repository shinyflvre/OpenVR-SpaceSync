// SPDX-License-Identifier: AGPL-3.0-only
// Added by Shinyflvres, 2026-08-23. Part of SpaceSync, a modified version of OpenVR-SpaceOverride by Nyabsi (AGPL-3.0). See NOTICE.md

#pragma once

#include <imgui.h>

#include <initializer_list>
#include <string>
#include <vector>

namespace ui
{
	struct Palette
	{
		unsigned page          = 0x111113;
		unsigned tile          = 0x1c1c21;
		unsigned tileHover     = 0x222228;
		unsigned edge          = 0x34343a;
		unsigned line          = 0x2c2c31;
		unsigned tabLine       = 0x33333a;
		unsigned card          = 0x1b1b20;
		unsigned cardEdge      = 0x38383f;
		unsigned cardLine      = 0x393940;
		unsigned heroEdge      = 0x463b54;
		unsigned heroText      = 0xd2c7df;
		unsigned ink           = 0xf4f4f6;
		unsigned white         = 0xffffff;
		unsigned mute          = 0xaaaab1;
		unsigned dim           = 0x91919b;
		unsigned violet        = 0xc3a6ff;
		unsigned warn          = 0xffa387;
		unsigned bad           = 0xee8a86;
		unsigned button        = 0x27272e;
		unsigned buttonEdge    = 0x393941;
		unsigned buttonHover   = 0x303037;
		unsigned picker        = 0x19191d;
		unsigned primary       = 0xd1baff;
		unsigned primaryHover  = 0xe2d4ff;
		unsigned primaryText   = 0x21172f;
		unsigned single        = 0xccb5ff;
		unsigned singleHover   = 0xddceff;
		unsigned singleText    = 0x20182e;
		unsigned danger        = 0xa13b46;
		unsigned dangerHover   = 0xb4444f;
		unsigned chips         = 0x101012;
		unsigned field         = 0x101014;
		unsigned radio         = 0x737381;
		unsigned toggle        = 0x505059;
		unsigned knob          = 0xeeeef3;
		unsigned knobOn        = 0x292333;
		unsigned method        = 0x282331;
		unsigned methodEdge    = 0x967cbf;
		unsigned plot          = 0x1c1923;
		unsigned plotRaw       = 0x93919f;
		unsigned plotSmooth    = 0xc4a4fd;
		unsigned viewport      = 0x0e0e10;
		unsigned modal         = 0x1a1a1f;
		unsigned modalEdge     = 0x403d49;
		unsigned backdrop      = 0x050508;
		unsigned candidate     = 0xc9afff;
		unsigned still         = 0x696773;
		unsigned track         = 0x3b3b3b;
		unsigned trackEdge     = 0x858585;
		unsigned scroll        = 0x484850;
		unsigned dotGood       = 0xb587ff;
		unsigned dotBad        = 0xb23b3b;
		unsigned dotIdle       = 0x8f8f97;
	};

	struct Fonts
	{
		ImFont* medium = nullptr;
		ImFont* semibold = nullptr;
		ImFont* bold = nullptr;
		ImFont* mono = nullptr;
	};

	extern Palette P;
	extern Fonts F;

	constexpr unsigned None = 0xff000000;

	void Init(float displayScale, bool srgbFramebuffer);
	void SetContentScale(float scale);
	void SetView(ImVec2 size);

	float S();
	float px(float css);
	float rem(float amount);
	float vw(float percent, float least, float most);
	float vh(float percent, float least, float most);
	float cq(float percent, float least, float most);
	float Container();
	float Gutter();
	float Space();
	float Radius();
	float Hair();
	float Snap(float v);

	ImVec4 ColV(unsigned rgb, float alpha = 1.0f);
	ImU32 Col(unsigned rgb, float alpha = 1.0f);
	unsigned Mix(unsigned a, unsigned b, float t);
	void PushOpacity(float opacity);
	void PopOpacity();

	struct Type
	{
		ImFont* font;
		float em;
		float spacing;
		float line;
	};

	struct Block
	{
		std::vector<std::string> lines;
		float width = 0.0f;
		float height = 0.0f;
	};

	Type Sized(ImFont* font, float em, float spacing = 0.0f, float line = 1.5f);
	Type Text(ImFont* font, float amount, float spacing = 0.0f, float line = 1.5f);
	Type Body();
	Type Strong();
	Type Small();
	Type Heading();
	Type Mono(float amount);

	float ImGuiSize(const Type& type);
	float Width(const Type& type, const char* text);
	Block Wrap(const Type& type, const char* text, float width, bool balance = false);
	std::string Shorten(const Type& type, const char* text, float width);
	void Put(ImDrawList* dl, const Type& type, ImVec2 pos, unsigned rgb, const char* text);
	void Put(ImDrawList* dl, const Type& type, ImVec2 pos, unsigned rgb, const Block& block);
	void PutCentered(ImDrawList* dl, const Type& type, ImVec2 top, unsigned rgb, const Block& block);

	struct Stop
	{
		float at;
		unsigned rgb;
	};

	struct Affine
	{
		float a = 1.0f, b = 0.0f, c = 0.0f, d = 1.0f, x = 0.0f, y = 0.0f;

		ImVec2 operator()(ImVec2 p) const { return ImVec2(a * p.x + c * p.y + x, b * p.x + d * p.y + y); }
		Affine moved(float mx, float my) const;
		Affine scaled(float sx, float sy) const;
		Affine turned(float radians) const;
	};

	void Box(ImDrawList* dl, ImVec2 a, ImVec2 b, unsigned fill, unsigned border, float radius, float fillAlpha = 1.0f);
	void GradientBox(ImDrawList* dl, ImVec2 a, ImVec2 b, float radius, float degrees, std::initializer_list<Stop> stops);
	void Stroke(ImDrawList* dl, const std::vector<ImVec2>& line, ImU32 col, float width, bool closed = false, bool round = true);
	void Path(ImDrawList* dl, const char* spec, const Affine& at, ImU32 fill, ImU32 stroke, float width);
	void Logo(ImDrawList* dl, ImVec2 pos, float width);
	void Chevron(ImDrawList* dl, ImVec2 center, ImU32 col, bool up = false);
	void Contours(ImDrawList* dl, ImVec2 a, ImVec2 b, float radius);
}
