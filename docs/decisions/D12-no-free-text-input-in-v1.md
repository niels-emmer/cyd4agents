# D12 — No free-text input in v1

**Date:** 2026-12-06 · **Status:** accepted

## Context

An agent sometimes wants a value only a human can supply: a name, a passphrase, a number outside a
predefined set, a short note. The panel has a **resistive, single-point** touchscreen and a 320×240
display; the only reliable gestures are tap and long-press. It also has no keypad hardware.

The alternatives were an on-screen keyboard, a numeric spinner, or restricting answers to choices.

## Decision

v1 has **no free-text input**. The human answers through:

- `ask` with 1–4 predefined options (tap one),
- `stepper` rows with `min`/`max`/`step` (tap `−`/`+`),
- `toggle` rows (tap to flip),
- `action` rows (tap to run a scene/event).

There is no text field, no keyboard, no handwriting and no voice.

## Why

- **A keyboard is a large, slow UI on this panel.** A usable on-screen keyboard needs dozens of
  widgets, a layout, shift/backspace and a text buffer — more objects than the entire row model, on a
  screen that already holds eight rows.
- **Resistive touch is poor for typing.** Single-point, per-board calibration, no multitouch; every
  key is a mis-tap risk, and the accuracy story is exactly why the project keeps taps large and few.
- **Choice covers the real questions.** “Deploy?”, “Which scene?”, “Warmer or cooler?” are option
  questions. A free-text answer is better typed on a phone or in the chat that is already open.
- **It keeps the contract bounded.** Options have slugs and a fixed count; a text field would add a
  variable-length string to the model, the JSON parser and the modal, eating the DRAM and validation
  budget for a rare case.

## Rejected alternatives

- **On-screen QWERTY.** Many widgets, slow, error-prone on resistive touch, and it displaces the
  rows that make the panel useful.
- **Numeric-only keypad.** Covers steppers badly (a stepper already does) and nothing else; still a
  keyboard's worth of widgets.
- **Handwriting / voice.** No digitiser, no microphone in v1; both are new hardware and new failure
  modes.
- **“Just a small text field” with the phone keyboard.** There is no phone keyboard; the device is
  the input surface.

## Consequences

- `ask` is multiple-choice. An agent that needs a name must ask for it in chat, or offer a choice of
  known values.
- `stepper` is the numeric input, bounded by `min`/`max`/`step` and persisted by the HA entity, not by
  a local text buffer.
- Free-text input is deferred alongside icons and audio; a future decision would need a different
  panel (capacitive) or a companion input path, not a bolt-on to this row model.
- The UI stays tap-only, which keeps the touch layer and the accessibility story simple.
</content>
