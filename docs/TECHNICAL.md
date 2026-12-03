# NFS13HighRate — technical notes

Target: `NFS13.exe` 1.5.0.0 (image base 0x400000, no ASLR). All addresses below are virtual addresses in that build.
The mod contains no game code; it only knows these addresses and the original bytes at them.

## 1. The game loop

- The game simulates in fixed ticks of 1/60 s. Each frame, the frame pacer (called at **0x46FBE2**, function 0xAC82B0)
  waits until enough real time has passed and returns how many ticks to run (normally 1).
- The tick length lives in the game object: `+0x10C` (one tick, float 1/60) and `+0x110` (double tick, 1/30).
  The game clock (`+0xC0`, 3 MHz units) advances by `trunc(dt · timescale · 3e6)` per tick.
- Rendering is pipelined by one frame and runs once per frame; `Present` happens on the main thread before the pacer.
- Online sessions run the pacer in a different mode (`pacer.mode == 2`); LockTo30 asks for 2 ticks per frame.

## 2. Principles

- **Parity:** at 60 Hz the mod must behave exactly like the original. Every replacement is bit-identical at dt = 1/60
  (rescaled constants equal the original bits, wrappers call the original unchanged).
- **All or nothing:** the executable's entry point, image size and every patch site are compared byte for byte before
  anything is written; on any mismatch nothing is patched and the reason goes to the log. Patches are written
  atomically and reverted on unload.
- **Passthrough:** online, with LockTo30, or whenever the game asks for something other than one tick per frame, the
  original pacer runs with the original dt; every rate fix behaves as at 60 Hz.
- The mod writes no files of the game and touches no network, licence or protection code.

## 3. Modules (`src/`)

| module | what it does |
|---|---|
| `main.cpp` | loads in `DllMain` of the ASI loader (before the game's `WinMain`), reads the ini, verifies, installs |
| `patch.*` | `PatchSet`: signature check, atomic write with rollback, rel32 call redirection, operand redirection |
| `timecore.*` | replaces the pacer call; Passthrough / Fixed / DisplayLocked / Variable; QPC + high-resolution waitable timer |
| `display.*` | exclusive-fullscreen refresh selection; refresh detection (QueryDisplayConfig); swap-chain state |
| `ratefix.*` | per-tick smoothing factors, traffic timer, camera shake, optional motion blur |
| `audiofix.*` | the game's audio update rate |
| `config.*`, `diag.*` | ini, log, exported telemetry block for test scripts |

### TimeCore modes

- **Fixed:** an exact time grid (integer QPC + remainder in 1/3e6 s), the same catch-up tolerance as the original
  (1/600 s), excess time dropped like the original's mode 1. Frame-time spread 0.04–0.08 ms (original: 0.33–0.52 ms).
- **DisplayLocked** (vsync on, rate = refresh): one tick per screen refresh, tick length = exact refresh period
  (e.g. 143.855 Hz). A leaky phase error absorbs jitter without drift. A watchdog falls back to Fixed when frames
  do not follow the refresh (2 × 2 s windows off by > 3 %, or 8 frames in a row shorter than 0.6 period — loading
  screens, minimised window) and retries after 5, 10, 20, 40, 60 s.
- **Variable** (experimental): tick length = frame time (1/360 … 1/30 s), fractional clock units carried over.
- **dt format:** the game truncates `dt · 3e6`, so dt is written as the smallest float f with f · 3e6 ≥ k,
  k = round(3e6 / Hz). The clock then advances exactly k units per tick (no drift); for k = 50000 this is the
  original 0x3C888889.
- **Transitions** to and from the original pacer re-synchronise its internal state, so there is no catch-up burst.

## 4. Patch list

| name | address | original | change | ini |
|---|---|---|---|---|
| FullscreenRefresh | 0x4036FB | `fld [0xF8B534]` (60.0) in display-mode selection | operand → the desktop refresh rate | `FullscreenRefresh` |
| PacerCall | 0x46FBE2 | `call 0xAC82B0` | → TimeCore | — |
| B1 | 0x5D4BF9 | camera pitch/height smoothing, K 0.12 | K → 1 − (1 − K)^(dt·60) | `CameraSmoothing` |
| B2, B3 | 0x5C8F67, 0x5C9077 | camera smoothing (air / ground), K 0.1 | same | `CameraSmoothing` |
| B4 | 0x5E1D3E | camera spring decay, K 0.05 | same | `CameraSmoothing` |
| B5 | 0x5C5DC4 | camera smoothing, K 0.1 | same | `CameraSmoothing` |
| B13 | 0x5E0840 | manual camera rotation speed, K 0.1 | same | `CameraSmoothing` |
| B8 | 0x5761F9 | vehicle value smoothing, K 0.05 | same | `VehicleSmoothing` |
| B9 | 0x5EE287 | traffic smoothing, K 0.1 | same | `TrafficSmoothing` |
| B10a/b, B11a/b | 0x6D3EE5, 0x6D3F30, 0x6D3F68, 0x6D3FB2 | player racer object fades (K 0.05 / 0.1) | same | `RacerSmoothing` |
| TrafficTiming | 0x5EFADD–0x5EFB73 | 10 Hz traffic timer advances only if dt is exactly 1/25, 1/30, 1/50 or 1/60 | the same steps for those values, `dt · 300` with carried fraction otherwise | `Traffic` |
| ShakeDecay ×4 | 0x5CF2C6, 0x5CF413, 0x5D0EE7, 0x5CD76D | impact shake strength `x -= x · K` per tick (K 0.165 / 0.1 / data) | K → 1 − (1 − K)^(dt·60) | `CameraShake` |
| ShakeGen ×6 | 0x5C0CE8, 0x5C9E05, 0x5CD2B0, 0x5CFCFD, 0x5D1254, 0x5E070E | shake generator: random-driven spring, one step per tick | steps 60 times per second of game time; in between, state and RNG are restored after the call | `CameraShake` |
| AudioGate | 0x4B542B | full audio update gate: last tick of the frame | last tick of the frame **and** ≥ 1/60 s since the previous update | `AudioRate` |
| AudioTick ×6 | 0x4B1809, 0x4B1A9A, 0x4B5254, 0x4B5300, 0x4B5366, 0x4B53AE | other "is this an audio tick" gates | every tick is an audio tick (as at 60 fps) | `AudioRate` |
| AudioUpdate | 0x4BADF8 | `call 0x4B5410` (audio manager update) | keeps the "audio tick" flag set afterwards | `AudioRate` |
| MotionBlur | 0x8CA3B6 | motion blur length = movement per frame | × (1/60)/dt | `MotionBlurMatch60` (off) |

Smoothing factors are read from the game's own memory at start-up (not stored in the mod) and recomputed when dt
changes. A self-check in the log confirms that at 1/60 all active factors equal the game's bit for bit.

### Why the audio fix

The game runs its full audio update (sound objects → command stream for the EAAudioCore mixer thread) once per
rendered frame. Above about 94 updates per second (90 fps fine, 100 fps broken, measured) the engine sound synthesiser
stops following the RPM: the pitch freezes and jumps, tyre sounds drop out. Other game systems treat the same gate as
"this is an audio tick" and fill per-tick data on it (e.g. the vehicle's audible-RPM modifiers), so only the command
stream is thinned out to 60 per second; every tick stays an audio tick.

### Why the camera shake fix

Measured with a simulated impact (strength set to 1): without the fix at 144 Hz the shake strength halves in 0.032 s
(60 Hz: 0.07–0.08 s) and the shake oscillates 72 times per second instead of ~30, with 2–2.5× smaller amplitude.
With the fix 144 Hz matches 60 Hz (0.070 s, 25–30 per second).

## 5. Verified (1920×1080, 143.855 Hz monitor)

- Frame time 6.951 ± 0.01 ms, game speed 1.0000 at 60…240 Hz; 6-minute stress test with random rate / Passthrough /
  vsync changes: real 361.18 s, game 361.19 s.
- Traffic heavy update exactly 10.00 per second at every rate.
- Smoothing A/B (pushing a smoothed value and timing its return): same half-life in seconds at 60–165 Hz.
- Vehicle physics unchanged: braking 160→0, acceleration and jumps match at 60/120/144 Hz.
- Engine sound in a stationary burnout: same pitch and behaviour at 60…240 Hz (without the fix: frozen above ~94 fps).
- Online session: Passthrough at 60.00 fps, back to the monitor rate after leaving.

## 6. Not covered / known limitations

- FLIP-model presentation and borderless window are not implemented (exclusive fullscreen and plain windowed work).
- `Mode=variable` is experimental and not tested on a VRR monitor yet.
- Unidentified per-tick smoothing spots are left as in the original (`UnknownSmoothing=0`).

## 7. Test helpers (`scripts/`)

- `modtel.py` reads the mod's exported telemetry (`NFS13HighRate_Telemetry`): mode, exact frame intervals, game
  speed; with `Debug=1` also commands (tick-rate override, forced Passthrough). Offline only.
- `install.py` / `devrun.sh` / `gameclose.py` / `gamectl.py`: development install and game control.
- `audiocap.cpp` (WASAPI loopback recorder, `build.cmd audiocap`), `audioana.py`, `burnsweep.sh`: audio A/B.
- `package.py`: release archives.
