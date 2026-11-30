// Names of what the firmware can show, in its own order (firmware/src/app/effects.c, fx_*.c, clockface.c,
// clockface2.c and clockface3.c). New ones go at the end: the panel saves the number.
import { size } from "./size.js?v=3d8b9ab";

export const EFFECTS = ["Plasma", "Fire", "Matrix rain", "Starfield", "Game of Life", "Fireworks", "Ripples", "Sparkles",
  "Rainbow swirl", "Tunnel", "Snake", "Pong", "Bouncing balls", "Equalizer",
  "Aurora", "Lava lamp", "Rainstorm", "DNA helix", "Warp speed", "Radar",
  "Rotozoom", "Twister", "Copper bars", "Shadebobs", "Kaleidoscope", "Julia fractal", "Moiré", "Sunburst",
  "Spirograph", "3D cube", "Synthwave", "Terrain flyover", "Plasma globe", "Tartan",
  "Ocean", "Falling sand", "Langton's ants", "Flock", "Galaxy", "Snowfall", "Aquarium", "Fireflies",
  "Maze", "Sorting", "Pendulum wave", "Brick breaker", "Meadow",
  /* fan-made, not by or with Embark Studios, who own THE FINALS (firmware/src/app/fx_finals.c) */
  "THE FINALS intro", "THE FINALS live", "THE FINALS cash-out", "THE FINALS spin", "THE FINALS chrome",
  "THE FINALS CRT", "THE FINALS neon", "THE FINALS shatter",
  /* synthwave (firmware/src/app/fx_synth.c) */
  "Neon mountains", "Neon drive", "Palm beach", "Neon city", "Laser tunnel", "Vector mountains", "Vaporwave",
  "VHS", "Laser show", "Cassette"];
export const CLOCKS = ["Digital with date", "Analog", "Binary", "Big digits", "Digits on plasma",
  "Flip cards", "Nixie tubes", "Rings", "Day and night sky", "Pong clock",
  "Words", "Berlin clock", "Fibonacci", "Morphing digits", "Hourglass", "Falling bricks", "Matrix digits",
  "Fire digits", "LCD watch", "Neon sign", "Dice", "Moon phase", "Orbit", "Progress", "Colour code", "Roman numerals",
  "Falling blocks", "Count the squares", "Abacus", "Oscilloscope", "Clock of clocks", "Station clock", "Cuckoo clock",
  "VFD", "Flip-dot", "Terminal", "Odometer", "Candle", "Decimal time", "Radar", "Ticker", "Melting clock", "3D digits"];
export const MODES = ["Effect", "Clock", "Text", "Picture or drawing", "Equalizer", "Scoreboard", "Stopwatch",
  "Test pattern", "Starting up", "Animation", "Welcome screen"];
export const TESTS = ["Orientation marker", "Colour bars", "Brightness ramps", "Checkerboard", "Row sweep", "Column sweep", "All white"];
export const fxIndex = (name) => Math.max(0, EFFECTS.indexOf(name));
/* the effect and clock previews: previews/ for 32 x 32, previews/<w>x<h>/ for the released JieLi panels, which
   draw at their own size (tools/sim/make_previews.py); other sizes show the 32 x 32 ones */
const PREVIEW_SIZES = ["32x16", "96x16", "48x24", "64x32", "192x32"];
export const nativePreviews = () => PREVIEW_SIZES.includes(`${size.w}x${size.h}`);
export const previewDir = () => (nativePreviews() ? `previews/${size.w}x${size.h}` : "previews");
export const previewOf = (kind, i) => `${previewDir()}/${kind}-${String(i).padStart(2, "0")}`;
