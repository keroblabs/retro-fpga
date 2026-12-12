# VT100 Module — Specification & Implementation Guide

> **Project:** Apple CPLD Emulator
> **Date:** 15 March 2026
> **Status:** Design Specification (pre-implementation)

Related references:
- `docs/driver_api_reference.md` (portable application/embedded driver API)
- `docs/sdl_wrapper_reference.md` (host SDL wrapper usage)

---

## Table of Contents

1. [Overview](#1-overview)
2. [Architecture](#2-architecture)
3. [Module Design](#3-module-design)
4. [VT100 Command Reference](#4-vt100-command-reference)
   - 4.1 [Keyboard Output Sequences](#41-keyboard-output-sequences)
   - 4.2 [Mouse Tracking — Enable/Disable Sequences](#42-mouse-tracking--enabledisable-sequences)
   - 4.3 [Mouse Event Report Sequences](#43-mouse-event-report-sequences)
   - 4.4 [LCD / Terminal Output Sequences](#44-lcd--terminal-output-sequences)
5. [Reference Session](#5-reference-session)
6. [Application API](#6-application-api)
7. [Driver API (Application-Facing)](#7-driver-api-application-facing)
8. [Portability Notes](#8-portability-notes)
9. [Mixing Low-Level and VT100 APIs](#9-mixing-low-level-and-vt100-apis)

---

## 1. Overview

The VT100 module provides a character-stream terminal interface that sits **on top of** the
existing low-level driver layer (`keyraw_driver`, `mouse_driver`, `lcd_driver`). It unifies
keyboard input, mouse events, and LCD text output into a single pair of byte streams
(input / output) that speak a VT100-compatible escape-sequence protocol.

### Design Goals

| Goal | Detail |
|------|--------|
| **Standard VT100 keyboard** | Arrow keys, function keys, and editing keys emit standard VT100/ANSI escape sequences. |
| **Standard VT100 terminal display** | Text mode output to the LCD uses standard VT100 cursor/erase/attribute sequences. |
| **Non-standard mouse extensions** | Pixel-coordinate and delta mouse tracking via private-mode sequences (`ESC[?9000h` – `ESC[?9003h`). |
| **Character I/O model** | The module exposes a simple `read` / `write` byte-stream API, just like a serial port. |
| **Portability** | Zero SDL or OS dependencies in the VT100 module itself — only calls into the existing driver API. Designed to be compiled on embedded targets that implement the same driver layer. |
| **Optional layer** | The module is activated by initialising and using it. If unused, the existing low-level struct-based APIs continue to work identically. |

### Relationship to Existing Drivers

```
┌─────────────────────────────────────────────────────────┐
│                   Application Code                       │
│                                                          │
│   ┌──────────────┐              ┌─────────────────────┐ │
│   │  Low-Level    │              │   VT100 Module       │ │
│   │  Struct API   │              │  (character stream)  │ │
│   │  (direct)     │              │                      │ │
│   └──────┬───────┘              └──────────┬──────────┘ │
│          │                                  │            │
│          │       ┌──────────────────────────┤            │
│          │       │                          │            │
│   ┌──────▼───────▼──┐  ┌──────────┐  ┌─────▼──────┐    │
│   │  keyraw_driver   │  │ mouse_   │  │ lcd_driver │    │
│   │  (keyboard)      │  │ driver   │  │ (display)  │    │
│   └──────────────────┘  └──────────┘  └────────────┘    │
│                                                          │
│   ┌──────────────────────────────────────────────────┐   │
│   │           Host Wrapper / Hardware                 │   │
│   └──────────────────────────────────────────────────┘   │
└─────────────────────────────────────────────────────────┘
```

> **Important:** It is not recommended to mix direct low-level mouse polling with
> the VT100 module simultaneously, because both would consume the same platform-driven
> mouse event source and can produce unpredictable results.

---

## 2. Architecture

### 2.1 File Layout

All VT100-specific code resides in a dedicated folder:

```
vt100/
    vt100.h              — Public API header
    vt100_internal.h     — Internal types and constants
    vt100_keyboard.c     — Keyboard → VT100 sequence encoder
    vt100_mouse.c        — Mouse → VT100 sequence encoder + mode state machine
    vt100_terminal.c     — VT100 sequence parser → LCD text-mode renderer
    vt100_core.c         — Init, process loop, I/O buffer management
```

### 2.2 Data Flow

```
                       ┌─────────────────┐
    Host keyboard ─────► │  keyraw_driver   │ ──► vt100_keyboard ──► OUTPUT BUFFER
                       └─────────────────┘                              │
                       ┌─────────────────┐                              │
    Host mouse ────────► │  mouse_driver   │ ──► vt100_mouse ────► OUTPUT BUFFER
                       └─────────────────┘                              │
                                                                        ▼
                                                                 ┌──────────┐
                                                                 │ App reads│
                                                                 │ vt100_   │
                                                                 │ read()   │
                                                                 └──────────┘

                       ┌─────────────────┐
  App writes ─────────►│  INPUT BUFFER   │ ──► vt100_terminal ──► lcd_driver
  vt100_write()        └─────────────────┘     (VT100 parser)    (text mode)
```

**Output buffer** (module → application): contains keyboard sequences and mouse report
sequences, generated from driver events.

**Input buffer** (application → module): contains VT100 escape sequences and printable
characters that the terminal parser interprets and renders to the LCD via `lcd_driver`
and the `draw` / `graphics` layer. This buffer also carries the mouse enable/disable
private-mode sequences that control the mouse tracking state machine.

### 2.3 Processing Model

The VT100 module requires a periodic call to `vt100_process()` from the main loop:

```c
while( running )
{
    vt100_process();        // drain buffers, update mouse state, render LCD
    /* ... rest of main loop ... */
}
```

Inside `vt100_process()`:

1. **Keyboard polling** — reads bytes from `keypad_driver_has_data()` /
   `keypad_driver_read_data()`, re-encodes control keys into VT100 sequences,
   pushes them into the output buffer.
2. **Mouse polling** — consumes mouse state/events via the non-deprecated
    application-facing mouse driver interfaces (`has_*_event` + `get_*`), and (when
    tracking is enabled) formats SGR-style mouse report sequences into the output
    buffer.
3. **Terminal parsing** — reads bytes from the input buffer, parses VT100/ANSI
   escape sequences and printable text, and calls `lcd_driver_*` and `draw_*`
   functions to render text on screen.  Also intercepts the private-mode mouse
   enable/disable sequences (`ESC[?9000h` … `ESC[?9003h/l`) to update internal
   tracking state.

---

## 3. Module Design

### 3.1 Internal State

```c
/* Mouse tracking modes (independent bits) */
#define VT100_MOUSE_CLICK_CHAR       (1 << 0)   /* ESC[?1000h — standard char coords   */
#define VT100_MOUSE_MOTION_CHAR      (1 << 1)   /* ESC[?1003h — standard motion         */
#define VT100_MOUSE_SGR_EXT          (1 << 2)   /* ESC[?1006h — SGR extended format     */
#define VT100_MOUSE_CLICK_PIXEL      (1 << 3)   /* ESC[?9000h — pixel click (non-std)   */
#define VT100_MOUSE_MOTION_PIXEL     (1 << 4)   /* ESC[?9001h — pixel motion (non-std)  */
#define VT100_MOUSE_CLICK_DELTA      (1 << 5)   /* ESC[?9002h — delta click (non-std)   */
#define VT100_MOUSE_MOTION_DELTA     (1 << 6)   /* ESC[?9003h — delta motion (non-std)  */

/* Terminal state */
typedef struct vt100_state_t_
{
    /* I/O buffers */
    buffer_data_t output_buffer_data;       /* module → app  (keyboard + mouse)     */
    uint8_t       output_buffer[ ... ];

    buffer_data_t input_buffer_data;        /* app → module  (terminal + commands)   */
    uint8_t       input_buffer[ ... ];

    /* Mouse tracking */
    uint32_t      mouse_mode;               /* bitmask of VT100_MOUSE_* flags       */
    uint8_t       last_button_mask;         /* for release detection                 */

    /* Terminal emulation */
    uint16_t      cursor_x;                 /* cursor column (character units)       */
    uint16_t      cursor_y;                 /* cursor row    (character units)       */
    uint16_t      fg_colour;                /* current foreground colour (RGB565)    */
    uint16_t      bg_colour;                /* current background colour (RGB565)    */
    uint8_t       font_index;               /* selected font (FONT_8x8 etc.)        */

    /* ESC sequence parser */
    uint8_t       esc_state;                /* parser state machine                  */
    uint8_t       esc_buf[ 32 ];            /* accumulated parameter bytes           */
    uint8_t       esc_len;                  /* bytes in esc_buf                      */

} vt100_state_t;
```

### 3.2 Keyboard Encoding

The VT100 module consumes the raw keypad driver's tagged byte stream and re-encodes
it. The keypad driver itself now exposes only the simple tagged key stream and does
not generate ESC-based VT100 key sequences. The VT100 module handles all
escape-sequence generation.

| Logical Key | VT100 Sequence |
|---------|---------------|
| Up | `ESC [ A` |
| Down | `ESC [ B` |
| Right | `ESC [ C` |
| Left | `ESC [ D` |
| Home | `ESC [ H` |
| End | `ESC [ F` |
| Insert | `ESC [ 2 ~` |
| Delete | `ESC [ 3 ~` |
| Page Up | `ESC [ 5 ~` |
| Page Down | `ESC [ 6 ~` |
| F1 | `ESC O P` |
| F2 | `ESC O Q` |
| F3 | `ESC O R` |
| F4 | `ESC O S` |
| F5 | `ESC [ 1 5 ~` |
| F6 | `ESC [ 1 7 ~` |
| F7 | `ESC [ 1 8 ~` |
| F8 | `ESC [ 1 9 ~` |
| F9 | `ESC [ 2 0 ~` |
| F10 | `ESC [ 2 1 ~` |
| F11 | `ESC [ 2 3 ~` |
| F12 | `ESC [ 2 4 ~` |
| Backspace | `0x7F` (DEL) |
| Enter | `0x0D` (CR) |
| Tab | `0x09` (HT) |
| Escape | `0x1B` (ESC) |
| Printable ASCII | Passed through verbatim (`0x20` – `0x7E`) |

> Only key-down events generate output sequences. Key-up events are suppressed in VT100
> mode (standard terminal behaviour).

### 3.3 Mouse Report Encoding

When mouse tracking is enabled, mouse events are formatted into SGR-style report
sequences and pushed into the output buffer. The format depends on the active tracking
mode.

---

## 4. VT100 Command Reference

### 4.1 Keyboard Output Sequences

See **Section 3.2** above for the full key-to-sequence mapping. The module generates
**standard VT100 / xterm** keyboard sequences. All sequences begin with `ESC` (`0x1B`).

### 4.2 Mouse Tracking — Enable/Disable Sequences

These are **written by the application** into the VT100 module's input stream to
enable or disable mouse tracking. The module's terminal parser intercepts them and
updates the internal mouse-mode bitmask; they are **not** rendered to the LCD.

#### Standard Sequences

| Sequence | Description | Mnemonic |
|----------|------------|----------|
| `ESC [ ? 1 0 0 0 h` | Enable click tracking (character coordinates) | Standard VT100 mouse |
| `ESC [ ? 1 0 0 0 l` | Disable all standard mouse tracking | |
| `ESC [ ? 1 0 0 3 h` | Enable any-event / motion tracking (character coordinates) | Includes hover |
| `ESC [ ? 1 0 0 3 l` | Disable motion tracking | |
| `ESC [ ? 1 0 0 6 h` | Enable SGR extended coordinate format | Recommended for >223 cols |
| `ESC [ ? 1 0 0 6 l` | Disable SGR extended format | |

#### Non-Standard Extensions (Private)

| Sequence | Description |
|----------|------------|
| `ESC [ ? 9 0 0 0 h` | Enable click tracking in **pixel coordinates** |
| `ESC [ ? 9 0 0 0 l` | Disable all non-standard pixel tracking |
| `ESC [ ? 9 0 0 1 h` | Enable motion tracking in **pixel coordinates** (includes hover) |
| `ESC [ ? 9 0 0 1 l` | Disable pixel motion tracking |
| `ESC [ ? 9 0 0 2 h` | Enable click tracking with **delta (relative) pixel coordinates** |
| `ESC [ ? 9 0 0 2 l` | Disable delta click tracking |
| `ESC [ ? 9 0 0 3 h` | Enable delta (relative) motion tracking in **pixel coordinates** |
| `ESC [ ? 9 0 0 3 l` | Disable delta motion tracking |

> Modes are **independent** and can be combined. For example, sending both `ESC[?9000h`
> and `ESC[?9003h` will generate click reports in absolute pixels AND motion reports
> in delta pixels.

> Sending `ESC[?9000l` disables **all** non-standard pixel tracking (clears 9000–9003).

#### Button Encoding (`Cb`)

The button byte `Cb` in mouse reports follows the xterm convention:

| Bit Range | Meaning |
|-----------|---------|
| Bits 0–1 | Button number: `00` = left, `01` = middle, `10` = right, `11` = release |
| Bit 2 | Shift held |
| Bit 3 | Meta (Alt) held |
| Bit 4 | Control held |
| Bit 5 | Motion event (drag / hover) |
| Bits 6–7 | `01` = scroll up, `10` = scroll down |

### 4.3 Mouse Event Report Sequences

Mouse reports are **generated by the module** and appear in the output buffer for the
application to read.

#### Standard Character-Coordinate Reports (modes 1000, 1003, with 1006)

Always uses SGR extended format when `ESC[?1006h` is active:

| Event | Sequence | Terminator |
|-------|----------|-----------|
| Button press | `ESC [ < Cb ; Cx ; Cy M` | `M` = press |
| Button release | `ESC [ < Cb ; Cx ; Cy m` | `m` = release |
| Drag / Hover | `ESC [ < Cb ; Cx ; Cy M` | `M` |

Where `Cb`, `Cx`, `Cy` are **decimal ASCII** numbers. `Cx` and `Cy` are 1-based
**character cell** coordinates.

#### Non-Standard Pixel-Coordinate Reports (modes 9000, 9001)

| Event | Sequence | Terminator |
|-------|----------|-----------|
| Button press / drag / hover | `ESC [ < Cb ; Px ; Py P` | `P` = pixel press |
| Button release | `ESC [ < Cb ; Px ; Py p` | `p` = pixel release |

Where `Px` and `Py` are **decimal ASCII** pixel coordinates (0-based), relative to
the window origin.

#### Non-Standard Delta Reports (modes 9002, 9003)

| Event | Sequence | Terminator |
|-------|----------|-----------|
| Button press / drag / hover | `ESC [ < Cb ; Dx ; Dy D` | `D` = delta press |
| Button release | `ESC [ < Cb ; Dx ; Dy m` | `m` = delta release (no motion) |

Where `Dx` and `Dy` are **signed decimal ASCII** delta values (may be negative).

#### Summary Table

| Coordinate Type | Press/Drag Terminator | Release Terminator |
|----------------|----------------------|-------------------|
| Character (standard) | `M` | `m` |
| Pixel absolute (non-std) | `P` | `p` |
| Delta relative (non-std) | `D` | `m` |

### 4.4 LCD / Terminal Output Sequences

The VT100 module implements a text-mode terminal emulator that renders to the LCD
via the existing `lcd_driver` and `graphics` / `draw` APIs. The application writes
VT100 sequences into the module's input buffer and they are rendered on screen.

#### Supported Control Characters

| Byte | Name | Action |
|------|------|--------|
| `0x07` | BEL | No-op (or optional visual bell) |
| `0x08` | BS | Move cursor left by one column (no erase) |
| `0x09` | HT | Move cursor to next tab stop (every 8 columns) |
| `0x0A` | LF | Move cursor down one row; scroll if at bottom |
| `0x0D` | CR | Move cursor to column 0 |
| `0x1B` | ESC | Begin escape sequence |

#### Supported Escape Sequences

| Sequence | Name | Action |
|----------|------|--------|
| `ESC [ Pn A` | CUU — Cursor Up | Move cursor up `Pn` rows (default 1) |
| `ESC [ Pn B` | CUD — Cursor Down | Move cursor down `Pn` rows (default 1) |
| `ESC [ Pn C` | CUF — Cursor Forward | Move cursor right `Pn` columns (default 1) |
| `ESC [ Pn D` | CUB — Cursor Back | Move cursor left `Pn` columns (default 1) |
| `ESC [ Py ; Px H` | CUP — Cursor Position | Move cursor to row `Py`, column `Px` (1-based) |
| `ESC [ Py ; Px f` | HVP — Horiz/Vert Position | Same as CUP |
| `ESC [ Pn J` | ED — Erase in Display | 0=below, 1=above, 2=all |
| `ESC [ Pn K` | EL — Erase in Line | 0=right, 1=left, 2=whole line |
| `ESC [ Pn S` | SU — Scroll Up | Scroll display up `Pn` lines |
| `ESC [ Pn T` | SD — Scroll Down | Scroll display down `Pn` lines |
| `ESC [ Ps m` | SGR — Select Graphic Rendition | Set text attributes and colours |
| `ESC [ ? Pd h` | DECSET — Private Mode Set | Enable private mode `Pd` (includes mouse modes) |
| `ESC [ ? Pd l` | DECRST — Private Mode Reset | Disable private mode `Pd` |
| `ESC [ 6 n` | DSR — Device Status Report | Module responds with `ESC [ Py ; Px R` (cursor position) |
| `ESC c` | RIS — Reset | Full terminal reset |

#### SGR Colour Codes (`ESC [ Ps m`)

Standard ANSI colour parameters:

| Parameter | Effect |
|-----------|--------|
| `0` | Reset all attributes |
| `1` | Bold / bright |
| `30` – `37` | Set foreground colour (standard 8) |
| `38 ; 5 ; n` | Set foreground to 256-colour index `n` |
| `39` | Default foreground |
| `40` – `47` | Set background colour (standard 8) |
| `48 ; 5 ; n` | Set background to 256-colour index `n` |
| `49` | Default background |
| `90` – `97` | Bright foreground |
| `100` – `107` | Bright background |

The module maps ANSI colour indices to RGB565 values for the LCD driver.

---

## 5. Reference Session

This section walks through a complete session showing how an application uses the
VT100 module from initialisation through keyboard input, mouse tracking, and terminal
output.

### 5.1 Initialisation

```c
#include "vt100.h"

int main( void )
{
    /* Initialise platform drivers (host wrapper or embedded BSP) */
    platform_drivers_init();

    /* Initialise the VT100 module on top of the existing drivers.
     * From this point, the module owns the keyboard and mouse event streams.
     * Do NOT consume low-level key/mouse data directly in parallel.
     * Use vt100_read() as the application input stream. */
    vt100_init();

    /* Main loop */
    while( sdl_is_running() )
    {
        vt100_process();

        /* Application logic ... */
        my_app_update();
    }

    return 0;
}
```

### 5.2 Writing Text to the Terminal

```c
/* Print "Hello, World!" at the current cursor position */
const char * msg = "Hello, World!\r\n";
vt100_write( ( const uint8_t * )msg, strlen( msg ) );

/* Move cursor to row 5, column 10 (1-based) and print in red */
const char * seq = "\x1b[5;10H"     /* CUP: row 5, col 10 */
                   "\x1b[31m"        /* SGR: red foreground */
                   "ERROR"
                   "\x1b[0m";        /* SGR: reset          */
vt100_write( ( const uint8_t * )seq, strlen( seq ) );

/* Clear the screen */
vt100_write( ( const uint8_t * )"\x1b[2J\x1b[H", 7 );  /* ED 2 + CUP home */
```

### 5.3 Reading Keyboard Input

```c
/* Poll for available input bytes (keyboard sequences) */
while( vt100_has_data() )
{
    uint8_t byte = vt100_read();

    /* Printable character */
    if( byte >= 0x20 && byte <= 0x7E )
    {
        printf( "Key: '%c'\n", byte );
    }
    /* Escape sequence start */
    else if( byte == 0x1B )
    {
        /* Read the rest of the sequence to identify the key.
         * For example: ESC [ A = Up arrow */
        uint8_t seq1 = vt100_read();    /* '[' */
        uint8_t seq2 = vt100_read();    /* 'A' */

        if( seq1 == '[' )
        {
            switch( seq2 )
            {
                case 'A': printf( "Up arrow\n" );    break;
                case 'B': printf( "Down arrow\n" );  break;
                case 'C': printf( "Right arrow\n" ); break;
                case 'D': printf( "Left arrow\n" );  break;
            }
        }
    }
    else if( byte == 0x0D )
    {
        printf( "Enter\n" );
    }
    else if( byte == 0x7F )
    {
        printf( "Backspace\n" );
    }
}
```

### 5.4 Enabling Mouse Tracking

Mouse tracking is controlled by writing private-mode enable sequences into the
VT100 module's input stream — the same way a real terminal application would.

```c
/* Enable pixel-coordinate click tracking (non-standard) */
vt100_write( ( const uint8_t * )"\x1b[?9000h", 8 );

/* Also enable pixel motion tracking (hover / drag reports) */
vt100_write( ( const uint8_t * )"\x1b[?9001h", 8 );

/* Now mouse reports will appear in the output stream.
 * Read them the same way as keyboard data: */
while( vt100_has_data() )
{
    uint8_t byte = vt100_read();

    if( byte == 0x1B )
    {
        /* Parse the mouse report:  ESC [ < Cb ; Px ; Py P */
        /* (Full parsing would accumulate digits between semicolons
         *  until the terminator character is received.) */
    }
    else
    {
        /* Regular keyboard byte */
    }
}

/* Disable all non-standard mouse tracking */
vt100_write( ( const uint8_t * )"\x1b[?9000l", 8 );
```

### 5.5 Enabling Standard Character-Cell Mouse Tracking

```c
/* Enable standard click tracking + SGR extended format */
vt100_write( ( const uint8_t * )"\x1b[?1000h", 8 );
vt100_write( ( const uint8_t * )"\x1b[?1006h", 8 );

/* Mouse reports now use character coordinates:
 * ESC [ < 0 ; 4 2 ; 1 5 M   (left press at column 42, row 15)
 * ESC [ < 0 ; 4 2 ; 1 5 m   (left release)                    */
```

### 5.6 Parsing a Complete Mouse Report

```c
/* Helper: read a decimal number from the VT100 stream until a delimiter */
static int vt100_read_decimal( uint8_t * terminator )
{
    int value = 0;
    uint8_t byte;
    while( vt100_has_data() )
    {
        byte = vt100_read();
        if( byte >= '0' && byte <= '9' )
        {
            value = value * 10 + ( byte - '0' );
        }
        else
        {
            *terminator = byte;
            return value;
        }
    }
    *terminator = 0;
    return value;
}

/* Parse: ESC [ < Cb ; Cx ; Cy T   where T is the terminator */
void handle_mouse_report( void )
{
    uint8_t term;

    /* Already consumed ESC, '[', '<' */
    int cb = vt100_read_decimal( &term );    /* Cb ; */
    int cx = vt100_read_decimal( &term );    /* Cx ; */
    int cy = vt100_read_decimal( &term );    /* Cy <terminator> */

    int button  = cb & 0x03;
    bool motion = ( cb & 0x20 ) != 0;
    bool press  = ( term == 'M' || term == 'P' || term == 'D' );

    switch( term )
    {
        case 'M': case 'm':
            printf( "Char  coords: btn=%d  col=%d  row=%d  %s\n",
                    button, cx, cy, press ? "press" : "release" );
            break;
        case 'P': case 'p':
            printf( "Pixel coords: btn=%d  x=%d  y=%d  %s\n",
                    button, cx, cy, press ? "press" : "release" );
            break;
        case 'D':
            printf( "Delta coords: btn=%d  dx=%d  dy=%d  press\n",
                    button, cx, cy );
            break;
    }
}
```

---

## 6. Application API

The VT100 module exposes a minimal, stream-oriented API. All functions are
non-blocking.

### 6.1 Lifecycle

```c
/**
 * Initialise the VT100 module. Must be called AFTER platform driver init.
 * Binds to the non-deprecated low-level keyboard/mouse interfaces,
 * initialises required buffer framework instances, and prepares
 * terminal emulator state.
 */
void vt100_init( void );

/**
 * Process pending I/O. Must be called periodically from the main loop.
 * - Drains keyboard events → encodes VT100 key sequences → output buffer.
 * - Drains mouse events → encodes mouse reports (if tracking enabled) → output buffer.
 * - Drains input buffer → parses VT100 sequences → renders to LCD.
 */
void vt100_process( void );
```

### 6.2 Output (Module → Application)

Keyboard sequences and mouse reports appear here.

```c
/**
 * Returns TRUE if there is at least one byte available to read.
 */
bool_t vt100_has_data( void );

/**
 * Read one byte from the output stream.
 * Returns 0 if no data is available.
 */
uint8_t vt100_read( void );

/**
 * Read up to max_size bytes into the provided buffer.
 * Returns the number of bytes actually read.
 */
uint32_t vt100_read_buffer( uint8_t * buffer, uint32_t max_size );
```

### 6.3 Input (Application → Module)

Terminal commands, printable text, and mouse-mode enable/disable sequences are
written here.

```c
/**
 * Write a single byte into the VT100 input stream.
 */
void vt100_write_byte( uint8_t byte );

/**
 * Write a buffer of bytes into the VT100 input stream.
 */
void vt100_write( const uint8_t * buffer, uint32_t size );
```

### 6.4 Terminal Query

```c
/**
 * Get current cursor position (0-based).
 */
void vt100_get_cursor( uint16_t * col, uint16_t * row );

/**
 * Get terminal dimensions in character cells.
 */
void vt100_get_size( uint16_t * cols, uint16_t * rows );
```

---

## 7. Driver API (Application-Facing)

The VT100 module is built on top of the following existing driver APIs. These are
documented here for reference. On an embedded target, these same function signatures
must be provided by the platform's BSP.

### 7.1 Keyboard Driver (`keyraw_driver`)

```c
void    keypad_driver_init( void );
void    keypad_driver_process( void );
bool_t  keypad_driver_has_data( void );
uint8_t keypad_driver_read_data( void );
```

**Tagged byte stream format** (output buffer):

| Tag | Followed by | Description |
|-----|------------|-------------|
| `0x01` (`INPUT_TAG_KEY_SPECIAL_KEYS`) | 1 byte: modifier bitmask | Modifier state change (Shift, Ctrl, Alt, etc.) |
| `0x02` (`INPUT_TAG_KEYDOWN`) | 1 byte: key value | Key press event |
| `0x03` (`INPUT_TAG_KEYUP`) | 1 byte: key value | Key release event |

**Current behavior note:**

- `keyraw_driver` no longer emits ESC (`0x1B`) bytes or ESC-based VT100 sequences.
- `keypad_driver_process()` is retained for compatibility and currently behaves as a no-op.

**Modifier bitmask bits:**

| Bit | Flag | Meaning |
|-----|------|---------|
| 0 | `SHIFT_FLAG` | Shift |
| 1 | `CAPS_FLAG` | Caps Lock |
| 2 | `CTRL_FLAG` | Control |
| 3 | `ALT_FLAG` | Alt |
| 4 | `ALTGR_FLAG` | Alt Gr |
| 5 | `WIN_FLAG` | Windows / Super |
| 6 | `CLOSEAPL_FLAG` | Close Apple (IIgs) |
| 7 | `OPENAPL_FLAG` | Open Apple (IIgs) |

**Removed API:**

`keypad_driver_write_command()` and the keypad VT100 command channel were removed.
Keyboard sequence generation is fully handled by the VT100 module.

### 7.2 Mouse Driver (`mouse_driver`)

```c
void    mouse_driver_init( void );
void    mouse_driver_process( void );

/* Non-deprecated APIs used by VT100 */
bool_t  mouse_driver_has_movement_event( void );
bool_t  mouse_driver_has_wheel_event( void );
void    mouse_driver_set_scale_mul( int32_t scale_mul );
void    mouse_driver_get_delta( int16_t * delta_x, int16_t * delta_y, uint8_t * button_mask );
void    mouse_driver_get_wheel( int32_t * wheel_x, int32_t * wheel_y );

/* Direct position query */
bool_t  mouse_driver_get_position( uint16_t * posx, uint16_t * posy, uint8_t * mask );
void    mouse_driver_set_position_bounds( uint16_t max_x, uint16_t max_y );
void    mouse_driver_get_position_bounds( uint16_t * max_x, uint16_t * max_y );

```

Mouse state is updated by the platform integration layer, and exposed to VT100 via
the application-facing polling API above. Movement and absolute position share one
movement-event flag, and wheel uses a separate wheel-event flag. The corresponding
flag is cleared when the application reads via `mouse_driver_get_delta()` /
`mouse_driver_get_position()` (movement) or `mouse_driver_get_wheel()` (wheel).

> SDL event callback APIs are host-integration details declared in
> `drivers_sdl.h` and are intentionally not part of the VT100/application-facing API.

**Removed API:**

The following mouse character-stream APIs were removed:

```c
bool_t  mouse_driver_has_data( void );
uint8_t mouse_driver_read_data( void );
void    mouse_driver_write_command( uint8_t * buffer, uint32_t max_size );
```

Mouse driver integration is now struct/state-only.

**Data structs:**

```c
typedef struct { int16_t delta_x; int16_t delta_y; uint8_t button_mask; } mouse_delta_data_t;
typedef struct { int32_t wheel_x; int32_t wheel_y;                     } mouse_wheel_data_t;
typedef struct { uint16_t pos_x;  uint16_t pos_y;  uint8_t button_mask; } mouse_absolute_data_t;
```

### 7.3 LCD Driver (`lcd_driver`)

```c
uint32_t lcd_driver_init( const char * name );
void     lcd_driver_clear_screen( void );
void     lcd_driver_update_window( void );
uint16_t lcd_driver_get_width( void );
uint16_t lcd_driver_get_height( void );
void     lcd_driver_set_pixel( uint16_t x, uint16_t y, uint16_t colour );
void     lcd_driver_fill_colour( uint16_t x, uint16_t y, uint16_t w, uint16_t h, uint16_t colour );
void     lcd_driver_show_bitmap_rgb( uint16_t x, uint16_t y, uint16_t w, uint16_t h, uint16_t * bmp, int transparent );
void     lcd_driver_do_scroll( uint16_t height );
```

The VT100 terminal renderer uses `lcd_driver_set_pixel` (via the `graphics` /
`draw_text` layer) to render characters, and `lcd_driver_fill_colour` to erase
regions. Scrolling is performed via `lcd_driver_do_scroll`.

### 7.4 Graphics / Draw Layer

```c
/* Font selection — used by VT100 terminal to set character cell size */
const font_data_t * draw_select_font( uint8_t font );

/* Text rendering — renders a string at pixel coordinates */
void draw_text( uint16_t posx, uint16_t posy, char * text, uint16_t fg, uint16_t bg );

/* Available fonts: FONT_4x6, FONT_8x8, FONT_12x16 */
```

The terminal character cell size is determined by the selected font. For example,
with `FONT_8x8` on a 640×480 LCD, the terminal is 80 columns × 60 rows.

### 7.5 Buffer Framework

```c
void     buffer_init( buffer_data_t * buf, uint8_t * mem, uint16_t size );
void     buffer_write( buffer_data_t * buf, uint8_t byte );
void     buffer_write_buffer( buffer_data_t * buf, uint8_t * data, uint16_t size );
uint8_t  buffer_read( buffer_data_t * buf );
uint8_t  buffer_peek( buffer_data_t * buf );
uint16_t buffer_read_buffer( buffer_data_t * buf, uint8_t * out, uint16_t size );
uint16_t buffer_get_size( buffer_data_t * buf );
uint16_t buffer_get_available_size( buffer_data_t * buf );
void     buffer_reset( buffer_data_t * buf );
bool_t   buffer_is_empty( buffer_data_t * buf );
bool_t   buffer_is_full( buffer_data_t * buf );
```

All VT100 module buffers use this ring-buffer implementation. The `buffer_data_t`
struct and its API are platform-agnostic and require only `<string.h>` and
`<stdint.h>`.

> **Normative requirement:** the VT100 module depends on the buffer framework and
> must use `buffer_data_t` for its input/output queues and parser staging buffers.

---

## 8. Portability Notes

The VT100 module is designed to be the **primary interface** for all emulator
implementations and targets, including embedded devices.

### Requirements for an Embedded Port

1. **Driver API stubs**: Provide implementations of the functions listed in
    Section 7 (keyboard, mouse, LCD, buffer). For VT100 integration, use the
    non-deprecated mouse/keyboard interfaces only.

2. **No OS dependencies**: The VT100 module itself uses no dynamic allocation
   (`malloc`), no threads, no file I/O, and no SDL calls. All platform interaction
   goes through the driver layer.

3. **Single-threaded model**: `vt100_process()` is called from the main loop.
   If the embedded target uses interrupts for input, the ISRs should write into
   the driver buffers (which are already designed for this via the `buffer_data_t`
   mutex field).

4. **Types**: The module uses the project's `types.h` which defines `bool_t`,
   `uint8_t`, `uint16_t`, `int16_t`, etc. These are standard on any C99+ target.

5. **Font data**: At least one font from `graphics/font_*.c` must be linked.

### Build Integration

Add the `vt100/` folder's source files to the build system alongside the existing
driver and graphics sources. No special compiler flags are required beyond those
already used for the project (C99 or later).

---

## 9. Mixing Low-Level and VT100 APIs

| Scenario | Safe? | Notes |
|----------|-------|-------|
| Using **only** low-level struct API (no VT100 init) | Yes | Original workflow, no change. |
| Using **only** VT100 module | Yes | Recommended path. |
| Using VT100 for keyboard + legacy mouse character API | No | Legacy mouse character API is deprecated and unsupported for VT100 integration. |
| Using VT100 for terminal output + low-level input readers | Partially | Safe only when the application does not concurrently consume the same keyboard/mouse event source. |
| Using LCD graphics API alongside VT100 terminal text | Yes | Graphics mode and text mode target different screen regions. The application must manage layout to avoid overwrites. |

---

*End of specification.*
