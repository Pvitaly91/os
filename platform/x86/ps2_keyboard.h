#pragma once
#include "core/devices.h"

// Decode translated Set 1 scan codes. Keep left/right modifier state separate;
// never leak a Ctrl chord as an ordinary printable key to another client.
typedef struct { unsigned shift,ctrl,extended,pause; } Ps2Keyboard;
static inline void ps2_keyboard_reset(Ps2Keyboard* k) {
    k->shift=k->ctrl=k->extended=k->pause=0;
}
static inline int ps2_key(Ps2Keyboard* k,uint8_t code) {
    static const char plain[] = "\0\0" "1234567890-=\0\0qwertyuiop[]\0\0asdfghjkl;'"
                                "\x60\0\\zxcvbnm,./\0*\0 ";
    static const char shifted[] = "\0\0!@#$%^&*()_+\0\0QWERTYUIOP{}\0\0ASDFGHJKL:\""
                                  "~\0|ZXCVBNM<>?\0*\0 ";

    if(k->pause){--k->pause;return 0;}
    if(code==0xe1){k->pause=5;k->extended=0;return 0;}
    if(code==0xe0){k->extended=1;return 0;}
    const unsigned extended=k->extended;k->extended=0;
    const unsigned released=code&0x80;code&=0x7f;
    if(code==0x1d){const unsigned bit=extended?2u:1u;if(released)k->ctrl&=~bit;else k->ctrl|=bit;return 0;}
    if(code==0x2a || code==0x36){
        // Extended fake Shift bytes belong to Print Screen, not modifiers.
        if(!extended){const unsigned bit=code==0x2a?1u:2u;if(released)k->shift&=~bit;else k->shift|=bit;}
        return 0;
    }
    if(released)return 0;
    if(k->ctrl){
        switch(code){case 0x2e:return K_COPY;case 0x2d:return K_CUT;case 0x2f:return K_PASTE;case 0x1e:return K_SELECT_ALL;case 0x2c:return K_UNDO;case 0x15:return K_REDO;default:return 0;}
    }
        switch (code) {
        case 1: return K_ESC;
        case 14: return K_BACK;
        case 15: return K_TAB;
        case 28: return K_ENTER;
        case 0x3b: return K_F1;
        case 0x47: return k->shift ? K_SELECT_HOME : K_HOME;
        case 0x4f: return k->shift ? K_SELECT_END : K_END;
        case 0x49: return K_PAGEUP;
        case 0x51: return K_PAGEDOWN;
        case 0x52: return K_INSERT;
        case 0x53: return k->shift ? K_DELETE_PERMANENT : K_DELETE;
        case 0x3c: return K_F2;
        case 0x3d: return K_F3;
        case 0x3e: return K_F4;
        case 0x3f: return K_F5;
        case 0x40: return K_F6;
        case 0x41: return K_F7;
        case 0x42: return K_F8;
        case 0x43: return K_F9;
        case 0x44: return K_F10;
        case 0x57: return K_F11;
        case 0x58: return K_F12;
        case 0x48: return k->shift ? K_SELECT_UP : K_UP;
        case 0x50: return k->shift ? K_SELECT_DOWN : K_DOWN;
        case 0x4b: return k->shift ? K_SELECT_LEFT : K_LEFT;
        case 0x4d: return k->shift ? K_SELECT_RIGHT : K_RIGHT;
        default: if (code < sizeof(plain) && plain[code])
                     return k->shift ? shifted[code] : plain[code];
        }

    return 0;
}
