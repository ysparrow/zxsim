import Foundation
import Carbon.HIToolbox

/// What to call a physical key in the user interface.
@MainActor
enum KeyName {
    private static let special: [Int: String] = [
        kVK_UpArrow: "↑", kVK_DownArrow: "↓", kVK_LeftArrow: "←", kVK_RightArrow: "→",
        kVK_Return: "Return", kVK_Space: "Space", kVK_Delete: "Backspace", kVK_ForwardDelete: "Forward Delete",
        kVK_Shift: "Left Shift", kVK_RightShift: "Right Shift", kVK_Control: "Left Control", kVK_RightControl: "Right Control",
        kVK_Option: "Left Option", kVK_RightOption: "Right Option",
        kVK_Home: "Home", kVK_End: "End", kVK_PageUp: "Page Up", kVK_PageDown: "Page Down", kVK_Help: "Help",
        kVK_ANSI_KeypadEnter: "Keypad Enter", kVK_ANSI_KeypadClear: "Keypad Clear",
        kVK_F1: "F1", kVK_F2: "F2", kVK_F3: "F3", kVK_F4: "F4", kVK_F5: "F5", kVK_F6: "F6", kVK_F7: "F7", kVK_F8: "F8",
        kVK_F9: "F9", kVK_F10: "F10", kVK_F11: "F11", kVK_F12: "F12", kVK_F13: "F13", kVK_F14: "F14", kVK_F15: "F15",
        kVK_F16: "F16", kVK_F17: "F17", kVK_F18: "F18", kVK_F19: "F19", kVK_F20: "F20",
    ]
    private static let keypad: Set<Int> = [
        kVK_ANSI_Keypad0, kVK_ANSI_Keypad1, kVK_ANSI_Keypad2, kVK_ANSI_Keypad3, kVK_ANSI_Keypad4, kVK_ANSI_Keypad5,
        kVK_ANSI_Keypad6, kVK_ANSI_Keypad7, kVK_ANSI_Keypad8, kVK_ANSI_Keypad9, kVK_ANSI_KeypadDecimal,
        kVK_ANSI_KeypadPlus, kVK_ANSI_KeypadMinus, kVK_ANSI_KeypadMultiply, kVK_ANSI_KeypadDivide, kVK_ANSI_KeypadEquals,
    ]

    static func of(_ keyCode: Int) -> String {
        if let s = special[keyCode] { return s }
        guard let s = character(keyCode) else { return "Key \(keyCode)" }
        return keypad.contains(keyCode) ? "Keypad \(s)" : s
    }

    /// The character on the key in the current Latin layout (so QWERTZ and AZERTY show what is printed,
    /// and a Cyrillic layout its Latin letters).
    private static func character(_ keyCode: Int) -> String? {
        guard let source = TISCopyCurrentASCIICapableKeyboardLayoutInputSource()?.takeRetainedValue(),
              let p = TISGetInputSourceProperty(source, kTISPropertyUnicodeKeyLayoutData) else { return nil }
        let data = Unmanaged<CFData>.fromOpaque(p).takeUnretainedValue() as Data
        var dead: UInt32 = 0, length = 0
        var chars = [UniChar](repeating: 0, count: 4)
        let status = data.withUnsafeBytes { raw -> OSStatus in
            guard let layout = raw.baseAddress?.assumingMemoryBound(to: UCKeyboardLayout.self) else { return -1 }
            return UCKeyTranslate(layout, UInt16(keyCode), UInt16(kUCKeyActionDisplay), 0, UInt32(LMGetKbdType()),
                                  OptionBits(kUCKeyTranslateNoDeadKeysMask), &dead, chars.count, &length, &chars)
        }
        guard status == noErr, length > 0 else { return nil }
        let s = String(utf16CodeUnits: chars, count: length).uppercased()
        return s.unicodeScalars.allSatisfy { $0.value > 0x20 && $0.value != 0x7F } ? s : nil
    }
}
