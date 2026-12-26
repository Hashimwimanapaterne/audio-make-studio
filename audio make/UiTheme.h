// Colours, fonts and drawing for the main window.
#pragma once

#include <windows.h>
#include <commctrl.h>
#include <string>
#include <vector>

// Turns on the current Windows control styles (needed for custom-drawn buttons).
#ifdef _MSC_VER
#pragma comment(linker, "/manifestdependency:\"type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")
#endif

namespace theme
{
	constexpr COLORREF Background = RGB(243, 244, 246);
	constexpr COLORREF Card = RGB(255, 255, 255);
	constexpr COLORREF Border = RGB(222, 225, 230);
	constexpr COLORREF Text = RGB(17, 24, 39);
	constexpr COLORREF Muted = RGB(95, 103, 117);
	constexpr COLORREF Accent = RGB(79, 70, 229);
	constexpr COLORREF AccentHover = RGB(67, 56, 202);
	constexpr COLORREF AccentPressed = RGB(55, 48, 163);
	constexpr COLORREF Button = RGB(255, 255, 255);
	constexpr COLORREF ButtonHover = RGB(238, 242, 255);
	constexpr COLORREF ButtonPressed = RGB(224, 231, 255);
	constexpr COLORREF Disabled = RGB(243, 244, 246);
	constexpr COLORREF DisabledText = RGB(156, 163, 175);

	inline std::vector<RECT>& Cards()
	{
		static std::vector<RECT> cards;
		return cards;
	}

	inline HBRUSH BackgroundBrush()
	{
		static HBRUSH brush = CreateSolidBrush(Background);
		return brush;
	}

	inline HBRUSH CardBrush()
	{
		static HBRUSH brush = CreateSolidBrush(Card);
		return brush;
	}

	inline void RoundedBox(HDC dc, const RECT& box, COLORREF fill, COLORREF border, int radius)
	{
		HBRUSH brush = CreateSolidBrush(fill);
		HPEN pen = CreatePen(PS_SOLID, 1, border);
		HGDIOBJ oldBrush = SelectObject(dc, brush);
		HGDIOBJ oldPen = SelectObject(dc, pen);
		RoundRect(dc, box.left, box.top, box.right, box.bottom, radius, radius);
		SelectObject(dc, oldBrush);
		SelectObject(dc, oldPen);
		DeleteObject(brush);
		DeleteObject(pen);
	}

	inline void PaintWindow(HWND window)
	{
		PAINTSTRUCT paint{};
		HDC dc = BeginPaint(window, &paint);
		FillRect(dc, &paint.rcPaint, BackgroundBrush());
		for (const RECT& card : Cards()) RoundedBox(dc, card, Card, Border, 14);
		EndPaint(window, &paint);
	}

	// Gives labels the colour of whatever they sit on.
	inline HBRUSH ControlColor(HWND window, HDC dc, HWND control, bool muted)
	{
		RECT box{};
		GetWindowRect(control, &box);
		MapWindowPoints(nullptr, window, reinterpret_cast<POINT*>(&box), 2);
		const POINT corner{ box.left + 1, box.top + 1 };
		bool onCard = false;
		for (const RECT& card : Cards()) onCard = onCard || PtInRect(&card, corner) != FALSE;
		SetTextColor(dc, muted ? Muted : Text);
		SetBkColor(dc, onCard ? Card : Background);
		return onCard ? CardBrush() : BackgroundBrush();
	}

	inline LRESULT DrawButton(const NMCUSTOMDRAW& draw, bool primary, HFONT font)
	{
		if (draw.dwDrawStage != CDDS_PREPAINT) return CDRF_DODEFAULT;
		const bool disabled = (draw.uItemState & CDIS_DISABLED) != 0;
		const bool pressed = (draw.uItemState & CDIS_SELECTED) != 0;
		const bool hover = (draw.uItemState & CDIS_HOT) != 0;
		COLORREF fill = pressed ? ButtonPressed : (hover ? ButtonHover : Button);
		COLORREF border = hover || pressed ? Accent : Border;
		COLORREF text = Text;
		if (primary)
		{
			fill = pressed ? AccentPressed : (hover ? AccentHover : Accent);
			border = fill;
			text = Card;
		}
		if (disabled)
		{
			fill = Disabled;
			border = Border;
			text = DisabledText;
		}
		RECT box = draw.rc;
		FillRect(draw.hdc, &box, CardBrush());
		RoundedBox(draw.hdc, box, fill, border, 10);
		if (draw.uItemState & CDIS_FOCUS)
		{
			RECT focus = box;
			InflateRect(&focus, -3, -3);
			DrawFocusRect(draw.hdc, &focus);
		}
		wchar_t label[128]{};
		GetWindowTextW(draw.hdr.hwndFrom, label, ARRAYSIZE(label));
		HGDIOBJ oldFont = SelectObject(draw.hdc, font);
		SetBkMode(draw.hdc, TRANSPARENT);
		SetTextColor(draw.hdc, text);
		DrawTextW(draw.hdc, label, -1, &box, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
		SelectObject(draw.hdc, oldFont);
		return CDRF_SKIPDEFAULT;
	}

	inline void AddTooltip(HWND window, HWND control, const wchar_t* text)
	{
		static HWND tips = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_ALWAYSTIP,
			0, 0, 0, 0, window, nullptr, nullptr, nullptr);
		TOOLINFOW info{};
		info.cbSize = TTTOOLINFOW_V2_SIZE;
		info.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
		info.hwnd = window;
		info.uId = reinterpret_cast<UINT_PTR>(control);
		info.lpszText = const_cast<wchar_t*>(text);
		SendMessageW(tips, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&info));
	}
}
