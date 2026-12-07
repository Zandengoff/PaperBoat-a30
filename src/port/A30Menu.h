#pragma once

// Miyoo A30 in-game menu: RESUME / CONTROLS / EXIT GAME, opened with HOME.
// Save/load state are intentionally not shown: snapshots only work within the
// process that created them. Modelled on the mk64-miyoomini port's menu_a30.c.
namespace A30Menu {

bool IsOpen();
void SetOpen(bool open);
void Toggle();

// Routes an A30 pad/key scancode (Ship::LusKbScancode) to the menu.
// Returns true when the menu consumed it, so the game must not see it.
bool HandleKey(int scancode);

// Draws the menu over the game frame. Call once per ImGui frame while open.
void Draw();

} // namespace A30Menu
