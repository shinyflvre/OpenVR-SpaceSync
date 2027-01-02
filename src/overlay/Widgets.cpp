// SPDX-License-Identifier: AGPL-3.0-only
// Added for SpaceSync, a modified version of OpenVR-SpaceOverride by Nyabsi (AGPL-3.0). See NOTICE.md

#include "Widgets.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace ui
{
	namespace
	{
		constexpr float Blocked = 0.54f;

		struct Paint
		{
			unsigned fill, hover, border, text;
		};

		Paint PaintOf(Kind kind)
		{
			switch (kind)
			{
			case Kind::Primary: return { P.primary, P.primaryHover, None, P.primaryText };
			case Kind::Danger: return { P.danger, P.dangerHover, P.buttonEdge, P.ink };
			case Kind::Flat: return { None, P.buttonHover, None, P.violet };
			case Kind::Single: return { P.single, P.singleHover, None, P.singleText };
			default: return { P.button, P.buttonHover, P.buttonEdge, P.ink };
			}
		}

		Type LabelOf(const Look& look)
		{
			return Text(look.kind == Kind::Single ? F.bold : F.semibold, look.size);
		}
	}

	Touch Hit(const char* id, ImVec2 a, ImVec2 b, bool enabled)
	{
		const ImVec2 before = ImGui::GetCursorScreenPos();
		ImGui::SetCursorScreenPos(a);
		ImGui::InvisibleButton(id, ImVec2(std::max(1.0f, b.x - a.x), std::max(1.0f, b.y - a.y)));
		Touch touch;
		touch.hovered = enabled && ImGui::IsItemHovered();
		touch.clicked = enabled && ImGui::IsItemClicked();
		if (touch.hovered)
			ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
		ImGui::SetCursorScreenPos(before);
		return touch;
	}

	ImVec2 ButtonSize(const char* label, const Look& look)
	{
		const Type type = LabelOf(look);
		const float border = look.kind == Kind::Flat ? 0.0f : px(2.0f);
		return ImVec2(Width(type, label) + 2.0f * rem(look.padX) + border, std::max(type.line + 2.0f * rem(look.padY) + border, rem(look.least)));
	}

	bool Button(const char* label, ImVec2 pos, const Look& look, bool enabled, float width)
	{
		const Type type = LabelOf(look);
		ImVec2 size = ButtonSize(label, look);
		if (width > 0.0f)
			size.x = width;
		const ImVec2 end(pos.x + size.x, pos.y + size.y);
		const Touch touch = Hit(label, pos, end, enabled);
		const Paint paint = PaintOf(look.kind);
		ImDrawList* dl = ImGui::GetWindowDrawList();
		if (!enabled)
			PushOpacity(Blocked);
		Box(dl, pos, end, touch.hovered ? paint.hover : paint.fill, paint.border, px(look.radius));
		const std::string text = Shorten(type, label, size.x - px(6.0f));
		Put(dl, type, ImVec2(pos.x + (size.x - Width(type, text.c_str())) * 0.5f, pos.y + (size.y - type.line) * 0.5f), paint.text, text.c_str());
		if (!enabled)
			PopOpacity();
		return touch.clicked;
	}

	ImVec2 ChipsSize(const char* const* labels, int count, const Type& type)
	{
		float width = px(6.0f) + px(2.0f) * static_cast<float>(count - 1);
		for (int i = 0; i < count; i++)
			width += Width(type, labels[i]) + 2.0f * rem(0.92f);
		return ImVec2(width, 1.5f * type.em + 2.0f * rem(0.44f) + px(6.0f));
	}

	int Chips(const char* id, ImVec2 pos, const char* const* labels, int count, int active, const Type& type)
	{
		ImDrawList* dl = ImGui::GetWindowDrawList();
		const ImVec2 size = ChipsSize(labels, count, type);
		Box(dl, pos, ImVec2(pos.x + size.x, pos.y + size.y), P.chips, P.line, px(6.0f));

		ImGui::PushID(id);
		int clicked = -1;
		float x = pos.x + px(3.0f);
		const float top = pos.y + px(3.0f), bottom = pos.y + size.y - px(3.0f);
		for (int i = 0; i < count; i++)
		{
			const float w = Width(type, labels[i]) + 2.0f * rem(0.92f);
			ImGui::PushID(i);
			const Touch touch = Hit(labels[i], ImVec2(x, top), ImVec2(x + w, bottom));
			ImGui::PopID();
			if (i == active || touch.hovered)
				Box(dl, ImVec2(x, top), ImVec2(x + w, bottom), P.buttonHover, None, px(4.5f));
			Put(dl, type, ImVec2(x + rem(0.92f), (top + bottom - type.line) * 0.5f), i == active ? P.white : P.mute, labels[i]);
			if (touch.clicked)
				clicked = i;
			x += w + px(2.0f);
		}
		ImGui::PopID();
		return clicked;
	}

	bool Select(const char* id, ImVec2 pos, float width, int* index, const char* const* items, int count)
	{
		const Type type = Text(F.semibold, 0.94f);
		const float height = type.line + 2.0f * rem(0.62f) + px(2.0f);
		const ImVec2 end(pos.x + width, pos.y + height);
		const int current = *index >= 0 && *index < count ? *index : 0;
		bool changed = false;

		ImGui::PushID(id);
		const bool wasOpen = ImGui::IsPopupOpen("##list");
		const Touch touch = Hit("##select", pos, end);
		if (touch.clicked && !wasOpen)
			ImGui::OpenPopup("##list");
		ImDrawList* dl = ImGui::GetWindowDrawList();
		Box(dl, pos, end, touch.hovered || wasOpen ? P.buttonHover : P.button, P.buttonEdge, px(6.0f));
		Put(dl, type, ImVec2(pos.x + rem(1.15f), pos.y + (height - type.line) * 0.5f), P.ink, items[current]);
		Chevron(dl, ImVec2(end.x - rem(0.95f), pos.y + height * 0.5f), Col(P.ink), wasOpen);

		const float pad = px(3.0f), row = type.line + 2.0f * rem(0.5f);
		const float list = row * static_cast<float>(count) + 2.0f * pad;
		const bool below = end.y + px(3.0f) + list < ImGui::GetIO().DisplaySize.y;
		ImGui::SetNextWindowPos(ImVec2(Snap(pos.x), Snap(below ? end.y + px(3.0f) : pos.y - px(3.0f) - list)));
		ImGui::SetNextWindowSize(ImVec2(width, list));
		ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding, px(6.0f));
		ImGui::PushStyleVar(ImGuiStyleVar_PopupBorderSize, Hair());
		if (ImGui::BeginPopup("##list", ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse))
		{
			ImDrawList* pl = ImGui::GetWindowDrawList();
			const ImVec2 origin = ImGui::GetWindowPos();
			for (int i = 0; i < count; i++)
			{
				const ImVec2 a(origin.x + pad, origin.y + pad + row * static_cast<float>(i)), b(origin.x + width - pad, a.y + row);
				const Touch item = Hit(items[i], a, b);
				if (item.hovered || i == current)
					pl->AddRectFilled(a, b, item.hovered ? Col(P.white, 0.04f) : Col(P.candidate, 0.08f), px(4.5f));
				Put(pl, type, ImVec2(pos.x + rem(1.15f), a.y + rem(0.5f)), i == current ? P.violet : P.ink, items[i]);
				if (item.clicked)
				{
					changed = i != current;
					*index = i;
					ImGui::CloseCurrentPopup();
				}
			}
			ImGui::EndPopup();
		}
		ImGui::PopStyleVar(2);
		ImGui::PopID();
		return changed;
	}

	void Radio(ImDrawList* dl, ImVec2 center, bool on)
	{
		dl->AddCircle(center, rem(0.56f) - Hair() * 0.5f, Col(on ? P.violet : P.radio), 0, Hair());
		if (on)
			dl->AddCircleFilled(center, rem(0.325f), Col(P.violet));
	}

	Panel::Panel(ImVec2 pos, float width, unsigned fill)
		: dl_(ImGui::GetWindowDrawList()), pos_(pos), width_(width), fill_(fill), y_(pos.y + Hair())
	{
		const bool narrow = Container() <= 525.0f;
		padX_ = narrow ? px(10.0f) : rem(1.35f);
		padY_ = narrow ? px(10.0f) : rem(1.1f);
		dl_->ChannelsSplit(2);
		dl_->ChannelsSetCurrent(1);
	}

	float Panel::Inner() const
	{
		return width_ - 2.0f * (padX_ + Hair());
	}

	Panel::Row Panel::Add(const char* id, float height, bool clickable, bool enabled)
	{
		const float top = y_;
		if (y_ > pos_.y + Hair())
		{
			lines_.push_back(y_);
			y_ += Hair();
		}
		Row row = { ImVec2(pos_.x + Hair() + padX_, y_ + padY_), Inner(), height, {} };
		y_ += height + 2.0f * padY_;
		if (clickable)
			row.touch = Hit(id, ImVec2(pos_.x, top), ImVec2(pos_.x + width_, y_), enabled);
		if (row.touch.hovered)
		{
			hoverTop_ = top;
			hoverBottom_ = y_;
		}
		return row;
	}

	float Panel::End()
	{
		const ImVec2 end(pos_.x + width_, y_ + Hair());
		dl_->ChannelsSetCurrent(0);
		Box(dl_, pos_, end, fill_, None, Radius());
		if (hoverBottom_ > hoverTop_)
		{
			const bool first = hoverTop_ <= pos_.y + Hair(), last = hoverBottom_ >= y_;
			const ImDrawFlags corners = (first ? ImDrawFlags_RoundCornersTop : 0) | (last ? ImDrawFlags_RoundCornersBottom : 0);
			dl_->AddRectFilled(ImVec2(Snap(pos_.x), Snap(hoverTop_)), ImVec2(Snap(end.x), Snap(last ? end.y : hoverBottom_)), Col(P.tileHover),
				Radius(), corners ? corners : ImDrawFlags_RoundCornersNone);
		}
		for (float y : lines_)
			dl_->AddRectFilled(ImVec2(Snap(pos_.x), Snap(y)), ImVec2(Snap(end.x), Snap(y) + Hair()), Col(P.line));
		Box(dl_, pos_, end, None, P.edge, Radius());
		dl_->ChannelsMerge();
		return end.y;
	}

	Copy MakeCopy(const char* label, const char* hint, float width, bool strong)
	{
		Copy copy;
		copy.label = Wrap(strong ? Strong() : Body(), label, width);
		if (hint && *hint)
			copy.hint = Wrap(Small(), hint, width);
		copy.height = copy.label.height + (copy.hint.height > 0.0f ? rem(0.25f) + copy.hint.height : 0.0f);
		return copy;
	}

	void PutCopy(ImDrawList* dl, const Copy& copy, ImVec2 pos, bool strong)
	{
		Put(dl, strong ? Strong() : Body(), pos, P.ink, copy.label);
		Put(dl, Small(), ImVec2(pos.x, pos.y + copy.label.height + rem(0.25f)), P.mute, copy.hint);
	}

	bool ToggleRow(Panel& panel, const char* label, const char* hint, bool on, bool enabled)
	{
		const ImVec2 size(rem(2.62f), rem(1.48f));
		const Copy copy = MakeCopy(label, hint, panel.Inner() - rem(1.0f) - size.x);
		const float height = std::max(copy.height, size.y);
		const Panel::Row row = panel.Add(label, height, true, enabled);
		ImDrawList* dl = ImGui::GetWindowDrawList();
		if (!enabled)
			PushOpacity(Blocked);
		PutCopy(dl, copy, ImVec2(row.pos.x, row.pos.y + (height - copy.height) * 0.5f));
		const ImVec2 a(row.pos.x + row.width - size.x, row.pos.y + (height - size.y) * 0.5f), b(a.x + size.x, a.y + size.y);
		const float knob = rem(0.56f);
		dl->AddRectFilled(a, b, Col(on ? P.violet : P.toggle), size.y * 0.5f);
		dl->AddCircleFilled(ImVec2(on ? b.x - rem(0.18f) - knob : a.x + rem(0.18f) + knob, (a.y + b.y) * 0.5f), knob, Col(on ? P.knobOn : P.knob));
		if (!enabled)
			PopOpacity();
		return row.touch.clicked;
	}

	bool RadioRow(Panel& panel, const char* label, const char* hint, bool on)
	{
		const float lead = rem(2.12f);
		const Copy copy = MakeCopy(label, hint, panel.Inner() - lead);
		const Panel::Row row = panel.Add(label, copy.height, true);
		ImDrawList* dl = ImGui::GetWindowDrawList();
		PutCopy(dl, copy, ImVec2(row.pos.x + lead, row.pos.y));
		Radio(dl, ImVec2(row.pos.x + rem(0.56f), row.pos.y + copy.height * 0.5f + rem(0.09f)), on);
		return row.touch.clicked;
	}

	bool SliderRow(Panel& panel, const char* label, const char* hint, double* value, double least, double most, double step, const char* format)
	{
		const bool stacked = Container() <= 525.0f;
		const float inner = panel.Inner();
		const float box = stacked ? inner : Container() <= 720.0f ? std::max(inner * 0.39f, px(158.0f)) : inner * 0.39f;
		const Type mono = Mono(0.92f);
		const float knob = px(6.0f), bar = px(6.0f), boxHeight = px(15.0f);
		const Copy copy = MakeCopy(label, hint, stacked ? inner : inner - box - rem(1.0f));
		const float height = stacked ? copy.height + rem(1.0f) + boxHeight : std::max(copy.height, boxHeight);
		const Panel::Row row = panel.Add(label, height);
		ImDrawList* dl = ImGui::GetWindowDrawList();
		PutCopy(dl, copy, ImVec2(row.pos.x, row.pos.y + (stacked ? 0.0f : (height - copy.height) * 0.5f)));

		const float right = row.pos.x + row.width;
		const float middle = stacked ? row.pos.y + height - boxHeight * 0.5f : row.pos.y + height * 0.5f;
		const float a = right - box + px(2.0f), b = std::max(a + 4.0f * knob, right - rem(5.7f) - rem(1.0f) - px(2.0f));

		bool changed = false;
		ImGui::PushID(label);
		const ImVec2 before = ImGui::GetCursorScreenPos();
		ImGui::SetCursorScreenPos(ImVec2(a, middle - px(11.0f)));
		ImGui::InvisibleButton("##slider", ImVec2(b - a, px(22.0f)));
		if (ImGui::IsItemHovered() || ImGui::IsItemActive())
			ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
		if (ImGui::IsItemActive())
		{
			const double t = std::min(1.0, std::max(0.0, static_cast<double>((ImGui::GetIO().MousePos.x - a - knob) / (b - a - 2.0f * knob))));
			const double v = std::min(most, least + std::floor(t * (most - least) / step + 0.5) * step);
			changed = v != *value;
			*value = v;
		}
		ImGui::SetCursorScreenPos(before);
		ImGui::PopID();

		const float t = static_cast<float>(std::min(1.0, std::max(0.0, (*value - least) / (most - least))));
		const float x = a + knob + t * (b - a - 2.0f * knob);
		const ImVec2 top(Snap(a), Snap(middle - bar * 0.5f)), end(Snap(b), Snap(middle - bar * 0.5f) + Snap(bar));
		dl->AddRectFilled(top, end, Col(P.track), bar * 0.5f);
		dl->AddRect(top, end, Col(P.trackEdge), bar * 0.5f, 0, Hair());
		dl->AddRectFilled(top, ImVec2(x, end.y), Col(P.violet), bar * 0.5f);
		dl->AddCircleFilled(ImVec2(x, (top.y + end.y) * 0.5f), knob, Col(P.violet));

		char text[48];
		std::snprintf(text, sizeof text, format, *value);
		Put(dl, mono, ImVec2(right - Width(mono, text), middle - mono.line * 0.5f), P.ink, text);
		return changed;
	}

	bool SelectRow(Panel& panel, const char* label, const char* hint, int* index, const char* const* items, int count)
	{
		float width = 0.0f;
		for (int i = 0; i < count; i++)
			width = std::max(width, Width(Text(F.semibold, 0.94f), items[i]));
		width += rem(3.2f);
		const Copy copy = MakeCopy(label, hint, panel.Inner() - rem(1.0f) - width, false);
		const float box = ButtonSize("").y;
		const float height = std::max(copy.height, box);
		const Panel::Row row = panel.Add(label, height);
		PutCopy(ImGui::GetWindowDrawList(), copy, ImVec2(row.pos.x, row.pos.y + (height - copy.height) * 0.5f), false);
		return Select(label, ImVec2(row.pos.x + row.width - width, row.pos.y + (height - box) * 0.5f), width, index, items, count);
	}

	void NoteRow(Panel& panel, const char* text)
	{
		const Block block = Wrap(Small(), text, panel.Inner());
		const Panel::Row row = panel.Add(text, block.height);
		Put(ImGui::GetWindowDrawList(), Small(), row.pos, P.mute, block);
	}

	bool BeginDialog(const char* id, float width, bool& open, bool closable)
	{
		if (!open)
			return false;
		if (!ImGui::IsPopupOpen(id))
			ImGui::OpenPopup(id);

		const ImVec2 screen = ImGui::GetIO().DisplaySize;
		width = Snap(std::min(width, screen.x * 0.94f));
		ImGui::SetNextWindowPos(ImVec2(screen.x * 0.5f, screen.y * 0.5f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
		ImGui::SetNextWindowSizeConstraints(ImVec2(width, 0.0f), ImVec2(width, screen.y * 0.9f));
		ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
		ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, px(12.0f));
		ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, Hair());
		ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarSize, px(8.0f));
		const bool visible = ImGui::BeginPopupModal(id, nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
			ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings);
		ImGui::PopStyleVar(4);
		if (!visible)
			return false;

		const ImVec2 a = ImGui::GetWindowPos(), size = ImGui::GetWindowSize();
		const bool outside = ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !ImGui::IsMouseHoveringRect(a, ImVec2(a.x + size.x, a.y + size.y), false);
		if (closable && !ImGui::IsWindowAppearing() && (outside || ImGui::IsKeyPressed(ImGuiKey_Escape, false)))
			open = false;
		return true;
	}

	void EndDialog(float bottom, bool open)
	{
		ImGui::SetCursorScreenPos(ImVec2(ImGui::GetCursorScreenPos().x, bottom));
		ImGui::Dummy(ImVec2(1.0f, 0.0f));
		if (!open)
			ImGui::CloseCurrentPopup();
		ImGui::EndPopup();
	}

	void DialogLine(float y)
	{
		const float x = ImGui::GetWindowPos().x;
		ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(x, Snap(y)), ImVec2(x + ImGui::GetWindowSize().x, Snap(y) + Hair()), Col(P.line));
	}
}
