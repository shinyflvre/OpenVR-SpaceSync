// SPDX-License-Identifier: AGPL-3.0-only
// Added for SpaceSync, a modified version of OpenVR-SpaceOverride by Nyabsi (AGPL-3.0). See NOTICE.md

#pragma once

#include "Theme.h"

namespace ui
{
	struct Touch
	{
		bool hovered = false;
		bool clicked = false;
	};

	Touch Hit(const char* id, ImVec2 a, ImVec2 b, bool enabled = true);

	enum class Kind { Normal, Primary, Danger, Flat, Single };

	struct Look
	{
		Kind kind = Kind::Normal;
		float size = 0.94f;
		float padX = 1.15f;
		float padY = 0.62f;
		float radius = 8.0f;
		float least = 0.0f;
	};

	ImVec2 ButtonSize(const char* label, const Look& look = {});
	bool Button(const char* label, ImVec2 pos, const Look& look = {}, bool enabled = true, float width = 0.0f);

	ImVec2 ChipsSize(const char* const* labels, int count, const Type& type);
	int Chips(const char* id, ImVec2 pos, const char* const* labels, int count, int active, const Type& type);

	bool Select(const char* id, ImVec2 pos, float width, int* index, const char* const* items, int count);
	void Radio(ImDrawList* dl, ImVec2 center, bool on);

	class Panel
	{
	public:
		struct Row
		{
			ImVec2 pos;
			float width;
			float height;
			Touch touch;
		};

		Panel(ImVec2 pos, float width, unsigned fill = P.tile);

		float Inner() const;
		Row Add(const char* id, float height, bool clickable = false, bool enabled = true);
		float End();

	private:
		ImDrawList* dl_;
		ImVec2 pos_;
		float width_;
		unsigned fill_;
		float y_;
		float padX_;
		float padY_;
		std::vector<float> lines_;
		float hoverTop_ = 0.0f;
		float hoverBottom_ = 0.0f;
	};

	struct Copy
	{
		Block label;
		Block hint;
		float height = 0.0f;
	};

	Copy MakeCopy(const char* label, const char* hint, float width, bool strong = true);
	void PutCopy(ImDrawList* dl, const Copy& copy, ImVec2 pos, bool strong = true);

	bool ToggleRow(Panel& panel, const char* label, const char* hint, bool on, bool enabled = true);
	bool RadioRow(Panel& panel, const char* label, const char* hint, bool on);
	bool SliderRow(Panel& panel, const char* label, const char* hint, double* value, double least, double most, double step, const char* format);
	bool SelectRow(Panel& panel, const char* label, const char* hint, int* index, const char* const* items, int count);
	void NoteRow(Panel& panel, const char* text);

	bool BeginDialog(const char* id, float width, bool& open, bool closable = true);
	void EndDialog(float bottom, bool open);
	void DialogLine(float y);
}
