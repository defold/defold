// Copyright 2020-2026 The Defold Foundation
// Copyright 2014-2020 King
// Copyright 2009-2014 Ragnar Svensson, Christian Murray
// Licensed under the Defold License version 1.0 (the "License"); you may not use
// this file except in compliance with the License.
//
// You may obtain a copy of the License, together with FAQs at
// https://www.defold.com/license
//
// Unless required by applicable law or agreed to in writing, software distributed
// under the License is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR
// CONDITIONS OF ANY KIND, either express or implied. See the License for the
// specific language governing permissions and limitations under the License.

#ifndef DM_PLATFORM_WINDOW_CONSTANTS_H
#define DM_PLATFORM_WINDOW_CONSTANTS_H

#ifdef __cplusplus
namespace dmPlatform
{
#endif
    // Printable keys use ASCII codes on all window backends. Letters use uppercase codes.
    enum PrintableKey
    {
        PLATFORM_KEY_SPACE     = ' ',
        PLATFORM_KEY_EXCLAIM   = '!',
        PLATFORM_KEY_QUOTEDBL  = '"',
        PLATFORM_KEY_HASH      = '#',
        PLATFORM_KEY_DOLLAR    = '$',
        PLATFORM_KEY_PERCENT   = '%',
        PLATFORM_KEY_AMPERSAND = '&',
        PLATFORM_KEY_QUOTE     = '\'',
        PLATFORM_KEY_LPAREN    = '(',
        PLATFORM_KEY_RPAREN    = ')',
        PLATFORM_KEY_ASTERISK  = '*',
        PLATFORM_KEY_PLUS      = '+',
        PLATFORM_KEY_COMMA     = ',',
        PLATFORM_KEY_MINUS     = '-',
        PLATFORM_KEY_PERIOD    = '.',
        PLATFORM_KEY_SLASH     = '/',

        PLATFORM_KEY_0 = '0',
        PLATFORM_KEY_1 = '1',
        PLATFORM_KEY_2 = '2',
        PLATFORM_KEY_3 = '3',
        PLATFORM_KEY_4 = '4',
        PLATFORM_KEY_5 = '5',
        PLATFORM_KEY_6 = '6',
        PLATFORM_KEY_7 = '7',
        PLATFORM_KEY_8 = '8',
        PLATFORM_KEY_9 = '9',

        PLATFORM_KEY_COLON     = ':',
        PLATFORM_KEY_SEMICOLON = ';',
        PLATFORM_KEY_LESS      = '<',
        PLATFORM_KEY_EQUALS    = '=',
        PLATFORM_KEY_GREATER   = '>',
        PLATFORM_KEY_QUESTION  = '?',
        PLATFORM_KEY_AT        = '@',

        PLATFORM_KEY_A = 'A',
        PLATFORM_KEY_B = 'B',
        PLATFORM_KEY_C = 'C',
        PLATFORM_KEY_D = 'D',
        PLATFORM_KEY_E = 'E',
        PLATFORM_KEY_F = 'F',
        PLATFORM_KEY_G = 'G',
        PLATFORM_KEY_H = 'H',
        PLATFORM_KEY_I = 'I',
        PLATFORM_KEY_J = 'J',
        PLATFORM_KEY_K = 'K',
        PLATFORM_KEY_L = 'L',
        PLATFORM_KEY_M = 'M',
        PLATFORM_KEY_N = 'N',
        PLATFORM_KEY_O = 'O',
        PLATFORM_KEY_P = 'P',
        PLATFORM_KEY_Q = 'Q',
        PLATFORM_KEY_R = 'R',
        PLATFORM_KEY_S = 'S',
        PLATFORM_KEY_T = 'T',
        PLATFORM_KEY_U = 'U',
        PLATFORM_KEY_V = 'V',
        PLATFORM_KEY_W = 'W',
        PLATFORM_KEY_X = 'X',
        PLATFORM_KEY_Y = 'Y',
        PLATFORM_KEY_Z = 'Z',

        PLATFORM_KEY_LBRACKET   = '[',
        PLATFORM_KEY_BACKSLASH  = '\\',
        PLATFORM_KEY_RBRACKET   = ']',
        PLATFORM_KEY_CARET      = '^',
        PLATFORM_KEY_UNDERSCORE = '_',
        PLATFORM_KEY_BACKQUOTE  = '`',

        PLATFORM_KEY_LBRACE = '{',
        PLATFORM_KEY_PIPE   = '|',
        PLATFORM_KEY_RBRACE = '}',
        PLATFORM_KEY_TILDE  = '~',
    };

#ifdef __cplusplus
    extern const int PLATFORM_KEY_START;
    extern const int PLATFORM_JOYSTICK_LAST;
    extern const int PLATFORM_KEY_ESC;
    extern const int PLATFORM_KEY_F1;
    extern const int PLATFORM_KEY_F2;
    extern const int PLATFORM_KEY_F3;
    extern const int PLATFORM_KEY_F4;
    extern const int PLATFORM_KEY_F5;
    extern const int PLATFORM_KEY_F6;
    extern const int PLATFORM_KEY_F7;
    extern const int PLATFORM_KEY_F8;
    extern const int PLATFORM_KEY_F9;
    extern const int PLATFORM_KEY_F10;
    extern const int PLATFORM_KEY_F11;
    extern const int PLATFORM_KEY_F12;
    extern const int PLATFORM_KEY_UP;
    extern const int PLATFORM_KEY_DOWN;
    extern const int PLATFORM_KEY_LEFT;
    extern const int PLATFORM_KEY_RIGHT;
    extern const int PLATFORM_KEY_LSHIFT;
    extern const int PLATFORM_KEY_RSHIFT;
    extern const int PLATFORM_KEY_LCTRL;
    extern const int PLATFORM_KEY_RCTRL;
    extern const int PLATFORM_KEY_LALT;
    extern const int PLATFORM_KEY_RALT;
    extern const int PLATFORM_KEY_TAB;
    extern const int PLATFORM_KEY_ENTER;
    extern const int PLATFORM_KEY_BACKSPACE;
    extern const int PLATFORM_KEY_INSERT;
    extern const int PLATFORM_KEY_DEL;
    extern const int PLATFORM_KEY_PAGEUP;
    extern const int PLATFORM_KEY_PAGEDOWN;
    extern const int PLATFORM_KEY_HOME;
    extern const int PLATFORM_KEY_END;
    extern const int PLATFORM_KEY_KP_0;
    extern const int PLATFORM_KEY_KP_1;
    extern const int PLATFORM_KEY_KP_2;
    extern const int PLATFORM_KEY_KP_3;
    extern const int PLATFORM_KEY_KP_4;
    extern const int PLATFORM_KEY_KP_5;
    extern const int PLATFORM_KEY_KP_6;
    extern const int PLATFORM_KEY_KP_7;
    extern const int PLATFORM_KEY_KP_8;
    extern const int PLATFORM_KEY_KP_9;
    extern const int PLATFORM_KEY_KP_DIVIDE;
    extern const int PLATFORM_KEY_KP_MULTIPLY;
    extern const int PLATFORM_KEY_KP_SUBTRACT;
    extern const int PLATFORM_KEY_KP_ADD;
    extern const int PLATFORM_KEY_KP_DECIMAL;
    extern const int PLATFORM_KEY_KP_EQUAL;
    extern const int PLATFORM_KEY_KP_ENTER;
    extern const int PLATFORM_KEY_KP_NUM_LOCK;
    extern const int PLATFORM_KEY_CAPS_LOCK;
    extern const int PLATFORM_KEY_SCROLL_LOCK;
    extern const int PLATFORM_KEY_PAUSE;
    extern const int PLATFORM_KEY_LSUPER;
    extern const int PLATFORM_KEY_RSUPER;
    extern const int PLATFORM_KEY_MENU;
    extern const int PLATFORM_KEY_BACK;
    extern const int PLATFORM_MOUSE_BUTTON_LEFT;
    extern const int PLATFORM_MOUSE_BUTTON_MIDDLE;
    extern const int PLATFORM_MOUSE_BUTTON_RIGHT;
    extern const int PLATFORM_MOUSE_BUTTON_1;
    extern const int PLATFORM_MOUSE_BUTTON_2;
    extern const int PLATFORM_MOUSE_BUTTON_3;
    extern const int PLATFORM_MOUSE_BUTTON_4;
    extern const int PLATFORM_MOUSE_BUTTON_5;
    extern const int PLATFORM_MOUSE_BUTTON_6;
    extern const int PLATFORM_MOUSE_BUTTON_7;
    extern const int PLATFORM_MOUSE_BUTTON_8;

    extern const int PLATFORM_JOYSTICK_1;
    extern const int PLATFORM_JOYSTICK_2;
    extern const int PLATFORM_JOYSTICK_3;
    extern const int PLATFORM_JOYSTICK_4;
    extern const int PLATFORM_JOYSTICK_5;
    extern const int PLATFORM_JOYSTICK_6;
    extern const int PLATFORM_JOYSTICK_7;
    extern const int PLATFORM_JOYSTICK_8;
    extern const int PLATFORM_JOYSTICK_9;
    extern const int PLATFORM_JOYSTICK_10;
    extern const int PLATFORM_JOYSTICK_11;
    extern const int PLATFORM_JOYSTICK_12;
    extern const int PLATFORM_JOYSTICK_13;
    extern const int PLATFORM_JOYSTICK_14;
    extern const int PLATFORM_JOYSTICK_15;
    extern const int PLATFORM_JOYSTICK_16;
}
#endif

#endif // DM_PLATFORM_WINDOW_CONSTANTS_H
