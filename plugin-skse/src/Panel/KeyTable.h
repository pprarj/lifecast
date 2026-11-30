// KeyTable.h
// Lifecast
//
// Every keyboard key the actor panel's open key may be, once: the DirectInput
// scan code, the name shown to the player, the browser's KeyboardEvent.code
// (both name the physical key, so the layout does not matter) and the suffix
// of the ImGuiKey. The validation (Panel/ActorProtocol.h), the page's capture
// and the SKSE Menu Framework view read this one list, so a key one of them
// accepts is a key all of them know.
//
// The keys the SKSE Menu Framework does not give to ImGui are not here, and
// are refused: the Windows and menu keys, the keypad's equal sign, F13 and up,
// and the extra keys of the ABNT2 and Japanese keyboards. Nor are Escape and
// the modifiers, which are never the open key.

#pragma once

#include <cstdint>
#include <string_view>

// ROW(scan code, "name", "KeyboardEvent.code", ImGuiKey_ suffix)
#define LIFECAST_KEY_TABLE(ROW) \
	ROW(0x02, "1", "Digit1", 1) \
	ROW(0x03, "2", "Digit2", 2) \
	ROW(0x04, "3", "Digit3", 3) \
	ROW(0x05, "4", "Digit4", 4) \
	ROW(0x06, "5", "Digit5", 5) \
	ROW(0x07, "6", "Digit6", 6) \
	ROW(0x08, "7", "Digit7", 7) \
	ROW(0x09, "8", "Digit8", 8) \
	ROW(0x0A, "9", "Digit9", 9) \
	ROW(0x0B, "0", "Digit0", 0) \
	ROW(0x0C, "-", "Minus", Minus) \
	ROW(0x0D, "=", "Equal", Equal) \
	ROW(0x0E, "Backspace", "Backspace", Backspace) \
	ROW(0x0F, "Tab", "Tab", Tab) \
	ROW(0x10, "Q", "KeyQ", Q) \
	ROW(0x11, "W", "KeyW", W) \
	ROW(0x12, "E", "KeyE", E) \
	ROW(0x13, "R", "KeyR", R) \
	ROW(0x14, "T", "KeyT", T) \
	ROW(0x15, "Y", "KeyY", Y) \
	ROW(0x16, "U", "KeyU", U) \
	ROW(0x17, "I", "KeyI", I) \
	ROW(0x18, "O", "KeyO", O) \
	ROW(0x19, "P", "KeyP", P) \
	ROW(0x1A, "[", "BracketLeft", LeftBracket) \
	ROW(0x1B, "]", "BracketRight", RightBracket) \
	ROW(0x1C, "Enter", "Enter", Enter) \
	ROW(0x1E, "A", "KeyA", A) \
	ROW(0x1F, "S", "KeyS", S) \
	ROW(0x20, "D", "KeyD", D) \
	ROW(0x21, "F", "KeyF", F) \
	ROW(0x22, "G", "KeyG", G) \
	ROW(0x23, "H", "KeyH", H) \
	ROW(0x24, "J", "KeyJ", J) \
	ROW(0x25, "K", "KeyK", K) \
	ROW(0x26, "L", "KeyL", L) \
	ROW(0x27, ";", "Semicolon", Semicolon) \
	ROW(0x28, "'", "Quote", Apostrophe) \
	ROW(0x29, "`", "Backquote", GraveAccent) \
	ROW(0x2B, "\\", "Backslash", Backslash) \
	ROW(0x2C, "Z", "KeyZ", Z) \
	ROW(0x2D, "X", "KeyX", X) \
	ROW(0x2E, "C", "KeyC", C) \
	ROW(0x2F, "V", "KeyV", V) \
	ROW(0x30, "B", "KeyB", B) \
	ROW(0x31, "N", "KeyN", N) \
	ROW(0x32, "M", "KeyM", M) \
	ROW(0x33, ",", "Comma", Comma) \
	ROW(0x34, ".", "Period", Period) \
	ROW(0x35, "/", "Slash", Slash) \
	ROW(0x37, "Num *", "NumpadMultiply", KeypadMultiply) \
	ROW(0x39, "Space", "Space", Space) \
	ROW(0x3A, "Caps Lock", "CapsLock", CapsLock) \
	ROW(0x3B, "F1", "F1", F1) \
	ROW(0x3C, "F2", "F2", F2) \
	ROW(0x3D, "F3", "F3", F3) \
	ROW(0x3E, "F4", "F4", F4) \
	ROW(0x3F, "F5", "F5", F5) \
	ROW(0x40, "F6", "F6", F6) \
	ROW(0x41, "F7", "F7", F7) \
	ROW(0x42, "F8", "F8", F8) \
	ROW(0x43, "F9", "F9", F9) \
	ROW(0x44, "F10", "F10", F10) \
	ROW(0x45, "Num Lock", "NumLock", NumLock) \
	ROW(0x46, "Scroll Lock", "ScrollLock", ScrollLock) \
	ROW(0x47, "Num 7", "Numpad7", Keypad7) \
	ROW(0x48, "Num 8", "Numpad8", Keypad8) \
	ROW(0x49, "Num 9", "Numpad9", Keypad9) \
	ROW(0x4A, "Num -", "NumpadSubtract", KeypadSubtract) \
	ROW(0x4B, "Num 4", "Numpad4", Keypad4) \
	ROW(0x4C, "Num 5", "Numpad5", Keypad5) \
	ROW(0x4D, "Num 6", "Numpad6", Keypad6) \
	ROW(0x4E, "Num +", "NumpadAdd", KeypadAdd) \
	ROW(0x4F, "Num 1", "Numpad1", Keypad1) \
	ROW(0x50, "Num 2", "Numpad2", Keypad2) \
	ROW(0x51, "Num 3", "Numpad3", Keypad3) \
	ROW(0x52, "Num 0", "Numpad0", Keypad0) \
	ROW(0x53, "Num .", "NumpadDecimal", KeypadDecimal) \
	ROW(0x57, "F11", "F11", F11) \
	ROW(0x58, "F12", "F12", F12) \
	ROW(0x9C, "Num Enter", "NumpadEnter", KeypadEnter) \
	ROW(0xB5, "Num /", "NumpadDivide", KeypadDivide) \
	ROW(0xB7, "Print Screen", "PrintScreen", PrintScreen) \
	ROW(0xC5, "Pause", "Pause", Pause) \
	ROW(0xC7, "Home", "Home", Home) \
	ROW(0xC8, "Up", "ArrowUp", UpArrow) \
	ROW(0xC9, "Page Up", "PageUp", PageUp) \
	ROW(0xCB, "Left", "ArrowLeft", LeftArrow) \
	ROW(0xCD, "Right", "ArrowRight", RightArrow) \
	ROW(0xCF, "End", "End", End) \
	ROW(0xD0, "Down", "ArrowDown", DownArrow) \
	ROW(0xD1, "Page Down", "PageDown", PageDown) \
	ROW(0xD2, "Insert", "Insert", Insert) \
	ROW(0xD3, "Delete", "Delete", Delete)

namespace Lifecast::Panel::KeyTable
{
	struct Key
	{
		int              dik;
		std::string_view name;
		std::string_view code;
	};

	inline constexpr Key kKeys[] = {
#define LIFECAST_KEY_ROW(dik, name, code, imgui) Key{ dik, name, code },
		LIFECAST_KEY_TABLE(LIFECAST_KEY_ROW)
#undef LIFECAST_KEY_ROW
	};

	// The row of a scan code, or nullptr.
	inline constexpr const Key* Find(std::int64_t a_dik)
	{
		for (const auto& k : kKeys) {
			if (k.dik == a_dik) {
				return &k;
			}
		}
		return nullptr;
	}

	// The scan code of a KeyboardEvent.code, or 0. Escape and the modifiers
	// are answered too: the capture has to know them to leave them alone.
	inline constexpr int FromCode(std::string_view a_code)
	{
		if (a_code == "Escape") {
			return 0x01;
		}
		if (a_code == "ShiftLeft") {
			return 0x2A;
		}
		if (a_code == "ShiftRight") {
			return 0x36;
		}
		if (a_code == "ControlLeft") {
			return 0x1D;
		}
		if (a_code == "ControlRight") {
			return 0x9D;
		}
		if (a_code == "AltLeft") {
			return 0x38;
		}
		if (a_code == "AltRight") {
			return 0xB8;
		}
		for (const auto& k : kKeys) {
			if (k.code == a_code) {
				return k.dik;
			}
		}
		return 0;
	}
}
