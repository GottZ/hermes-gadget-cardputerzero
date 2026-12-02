// What the port draws over the core's screen, as a hg::Display decorator:
//
//  - the composer: a full-screen text editor for a typed message (the
//    CardputerZero has a keyboard, so typing is a first-class way to talk);
//  - the key help page (Fn+H, as the store's key guide recommends);
//  - a toast: one line over the hint bar for a moment ("Volume 60%");
//  - a corner hint: a few words at the right end of the core's hint bar for a moment
//    (after the start: "Fn+H for hotkeys").
//
// The core keeps drawing underneath; every flush of rows the overlay covers is
// repainted with the overlay first, and closing it asks the core for a full
// redraw (take_redraw_request), so nothing of it stays on the panel.
#pragma once

#include <cstdint>
#include <deque>
#include <functional>
#include <string>

#include "hg/canvas.hpp"
#include "hg/hal.hpp"

namespace cz {

class Overlay final : public hg::Display {
 public:
  explicit Overlay(hg::Display& panel) : panel_(panel) {}

  // hg::Display
  hg::DisplayInfo info() const override { return panel_.info(); }
  uint16_t* framebuffer() override { return panel_.framebuffer(); }
  void flush(uint16_t y0, uint16_t y1) override;
  void set_backlight(uint8_t percent) override { panel_.set_backlight(percent); }
  bool take_redraw_request() override;

  // --- composer -------------------------------------------------------------
  static constexpr size_t kMaxChars = 1000;  // the protocol has no limit; a pocket keyboard does
  bool composing() const { return mode_ == Mode::Compose; }
  // `placeholder` shows in an empty draft, `footer` names the keys; empty: the message composer's.
  void open_composer(const std::string& title, const std::string& placeholder = {}, const std::string& footer = {});
  void insert(char c);
  void backspace();
  void erase_forward();
  void cursor_left();
  void cursor_right();
  void cursor_home();
  void cursor_end();
  void clear_line();
  // History of sent messages (newest last): Up/Down walk it, as in a shell.
  void history_prev();
  void history_next();
  // Closes the composer and returns its text (empty when there was none).
  std::string take();
  void close();
  const std::string& draft() const { return draft_; }
  size_t cursor() const { return cursor_; }

  // --- help -----------------------------------------------------------------
  bool help_open() const { return mode_ == Mode::Help; }
  void open_help(std::string text);  // lines separated by '\n'
  void help_scroll(int delta);

  // --- a page another module draws (setup, the app menu) -----------------------
  using Painter = std::function<void(hg::Canvas&)>;
  bool page_open() const { return mode_ == Mode::Page; }
  void open_page(Painter painter);  // replaces composer or help
  void page_changed() { if (mode_ == Mode::Page) refresh(); }

  // --- toast ----------------------------------------------------------------
  void toast(std::string text, uint32_t now_ms, uint32_t for_ms = 1500);
  void tick(uint32_t now_ms);  // ends an expired toast
  void end_toast();            // ESC: at once
  bool toast_showing() const { return !toast_.empty(); }

  // --- corner hint ------------------------------------------------------------
  // At the right end of the core's hint bar. While it is up the overlay draws that bar
  // itself: the core's hint (set_bar_text tells what it is) moves to the middle of the space
  // that is left, shortened with ".." if it has to be. A toast or a screen of the overlay
  // covers it; the time runs on.
  void set_bar_text(std::function<std::string()> text) { bar_text_ = std::move(text); }
  void corner_hint(std::string text, uint32_t now_ms, uint32_t for_ms);
  void end_corner_hint();
  bool corner_hint_showing() const { return !corner_.empty(); }
  const std::string& corner_text() const { return corner_; }

  bool active() const { return mode_ != Mode::None; }

 private:
  enum class Mode : uint8_t { None, Compose, Help, Page };
  void paint(int y0, int y1);
  void paint_compose(hg::Canvas& c);
  void paint_help(hg::Canvas& c);
  void paint_toast(hg::Canvas& c);
  void paint_corner(hg::Canvas& c);
  void corner_rows(int& y0, int& y1) const;
  void refresh();
  void toast_rows(int& y0, int& y1) const;

  hg::Display& panel_;
  Mode mode_ = Mode::None;
  bool repaint_ = false;
  std::string title_, draft_, placeholder_, footer_;
  size_t cursor_ = 0;
  std::deque<std::string> history_;
  int history_pos_ = -1;  // -1: the draft itself
  std::string stashed_;    // the draft while walking history
  std::string help_;
  int help_first_ = 0;
  Painter painter_;
  std::string toast_;
  uint32_t toast_until_ = 0;
  std::string corner_;
  std::function<std::string()> bar_text_;
  uint32_t corner_until_ = 0;
};

}  // namespace cz
