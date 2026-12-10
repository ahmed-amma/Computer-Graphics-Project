# RUSH ORDER (3D)

Third-person food delivery game. One C file, no libraries: Win32 + WGL + legacy (fixed-function) OpenGL, built from simple 3D shapes.

## Build (Windows)
- `build.bat`, or manually:
  - MinGW-w64: `gcc rushorder.c -o rushorder.exe -O2 -mwindows -lopengl32 -lgdi32 -luser32`
  - MSVC: `cl /O2 rushorder.c user32.lib gdi32.lib opengl32.lib`
- Progress is saved to `rushorder.sav` next to the exe.

## Flow
Main menu (Start / Controls / Exit, plus a small **Reset data** button) -> Garage (choose vehicle, unlock with money, buy upgrades) -> Drive a 180-second day -> Summary -> Garage.

## Controls
| Key | Action |
|---|---|
| W / S or Up / Down | accelerate / brake then reverse |
| A / D or Left / Right | steer |
| Space | handbrake |
| C or mouse wheel | camera distance |
| P / Esc | pause |
| F11 | fullscreen |
| Menus | mouse, or Up/Down + Enter (Left/Right switches vehicle in the garage) |

## Gameplay
- Orange beacons = restaurants with orders waiting (they expire after 60 s). Coloured beacons = where to deliver each order (colours match the boxes on your vehicle and the HUD). Slow down inside the ring to pick up / drop off.
- Food cools while carried; crashes damage its condition. Tip = base x heat x condition.
- HUD: heading-up minimap (one-way streets are blue with arrows, road works are red), floating distance markers, an arrow over your vehicle pointing at the nearest target.

## Vehicles and upgrades
| Vehicle | Capacity | Speed | Handling | Insulation | Price |
|---|---|---|---|---|---|
| Bike | 1 | low | best | worst | free |
| Scooter | 2 | mid | good | mid | $150 |
| Car | 3 | high | slower | good | $450 |
| Van | 5 | mid-high | slowest | best | $900 |

Each vehicle has its own upgrades, 3 levels each: Engine (+8% speed/accel), Handling (+10% steering), Thermal bag (-18% cooling), Bumper (-25% crash damage).

## Obstacles
- **Traffic**: AI cars drive lanes, obey one-way streets, avoid closed roads, brake for pedestrians and for you. Crashing stalls them and damages your food.
- **Pedestrians**: cross at zebra crossings. Hitting one costs a fine and badly damages the order.
- **One-way streets**: painted arrows; driving the wrong way costs money.
- **Construction**: a few road segments are closed each day (a different set every day) with barriers, cones and an excavator. Traffic routes around them, and so must you.
