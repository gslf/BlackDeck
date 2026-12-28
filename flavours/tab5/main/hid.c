/* Tab5 Keyboard HID mode already applies Aa and Sym. Ctrl is BlackDeck's ^.
 * A release has usage 0, even when another key is still held. */
#include "tab5.h"

int tab5_hid_key(uint8_t modifiers, uint8_t usage)
{
    bool shift = modifiers & 0x22, ctrl = modifiers & 0x11;
    int key;
    if (usage >= 4 && usage <= 29)
        key = (shift ? 'A' : 'a') + usage - 4;
    else if (usage >= 30 && usage <= 39)
        key = (shift ? "!@#$%^&*()" : "1234567890")[usage - 30];
    else if (usage >= 45 && usage <= 56)
        key = (shift ? "_+{}|~:\"~<>?" : "-=[]\\#;'`,./")[usage - 45];
    else switch (usage) {
    case 40: return ctrl ? K_OK : K_ENTER;
    case 41: return K_ESC;
    case 42: return K_BKSP;
    case 43: return K_TAB;
    case 44: key = ' '; break;
    case 79: return K_RIGHT;
    case 80: return K_LEFT;
    case 81: return K_DOWN;
    case 82: return K_UP;
    default: return K_NONE;
    }
    return ctrl ? CHORD(key) : key;
}
