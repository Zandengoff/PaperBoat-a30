#pragma once

#if defined(MIYOO_A30)
// The reference port's first-start screen (paper-mario game/port/port_assets_hh.c
// ui_draw): black screen, "PAPER MARIO" title, the ROM name, three body lines,
// a progress bar and a footer, in the 8x8 menu font. Drawn at twice the
// reference's 320x240 coordinates so it lands on the A30 panel at the same
// size the reference presents, and rendered through ImGui while the game is
// still extracting.
namespace A30BootScreen {

void Start();
void Finish();
bool Active();

// The ROM file name line (reference sSub). nullptr or "" clears it.
void SetSubtitle(const char* name);

// Stage line and progress (pct < 0 hides the bar; the reference uses the same
// negative value for its failure screens).
void Show(const char* stage, int pct);

// Failure screen: same layout, footer "Press any button to quit.".
void Fail(const char* l1, const char* l2, const char* l3);

void Draw();
void WaitForButton();

} // namespace A30BootScreen
#endif
