# Changelog

## 1.0.0 — 2026-12-03

First public release. NFS13.exe 1.5.0.0 (Steam / EA app / Origin).

- TimeCore: the game runs at the monitor refresh rate (or `TargetHz`) with a precise QPC timer; modes Passthrough,
  Fixed, DisplayLocked (one tick per refresh with vsync), Variable (experimental, VRR). Game speed exactly 1.0.
- DisplayCore: exclusive fullscreen uses the monitor refresh rate instead of 60 Hz.
- RateFix: per-tick smoothing (camera, vehicle, traffic, player racer object) behaves as at 60 fps; 10 Hz traffic
  timer works at any rate; impact camera shake keeps its 60 fps strength and length (`CameraShake`).
- AudioFix: the game's audio update stays at 60 per second — fixes the engine sound freezing and stuttering above
  ~94 fps (`AudioRate`).
- Online sessions and LockTo30 automatically use the original 60 Hz timer.
- DisplayLocked falls back to Fixed while vsync is not effective (loading screens, minimised window) and retries.
- All-or-nothing safety: on any byte mismatch (other game version, another mod on the same code) nothing is patched.
- At 60 Hz behaviour is bit-identical to the unmodified game.
