#include "overlay.hpp"

#include <algorithm>
#include <vector>

namespace cz {
namespace {

// The core's palette (firmware/core/src/ui.cpp), so the overlay reads as part of the device.
constexpr uint16_t kBg = hg::rgb565(10, 14, 20);
constexpr uint16_t kBar = hg::rgb565(24, 31, 42);
constexpr uint16_t kText = hg::rgb565(232, 238, 242);
constexpr uint16_t kDim = hg::rgb565(132, 146, 160);
constexpr uint16_t kAccent = hg::rgb565(242, 179, 61);
constexpr uint16_t kFaint = hg::rgb565(52, 62, 76);

constexpr int kScale = 2;      // 12x18 cells: readable on the 1.9" panel
constexpr int kPad = 6;
constexpr int kHeaderH = 18;
constexpr int kFooterH = 14;

int cell_w(int scale) { return 6 * scale; }

// Wraps `text` (ASCII from the keyboard) into rows of `cols`, hard-breaking: the
// cursor must map to a position, so no word moves to the next row. Returns the
// row and column of byte offset `cursor` too.
std::vector<std::string> hard_wrap(const std::string& text, int cols, size_t cursor, int& cur_row, int& cur_col) {
  std::vector<std::string> rows(1);
  cur_row = cur_col = 0;
  for (size_t i = 0; i <= text.size(); ++i) {
    if (i == cursor) {
      cur_row = static_cast<int>(rows.size()) - 1;
      cur_col = static_cast<int>(rows.back().size());
      if (cur_col == cols) {  // the cursor sits after a full row: show it at the next one's start
        rows.emplace_back();
        cur_row++;
        cur_col = 0;
      }
    }
    if (i == text.size()) break;
    if (static_cast<int>(rows.back().size()) == cols) rows.emplace_back();
    rows.back().push_back(text[i]);
  }
  return rows;
}

}  // namespace

void Overlay::flush(uint16_t y0, uint16_t y1) {
  if (active() || !toast_.empty()) paint(y0, y1);
  panel_.flush(y0, y1);
}

bool Overlay::take_redraw_request() {
  const bool mine = repaint_;
  repaint_ = false;
  return panel_.take_redraw_request() || mine;
}

void Overlay::refresh() {
  const auto d = info();
  paint(0, d.height);
  panel_.flush(0, d.height);
}

void Overlay::paint(int y0, int y1) {
  const auto d = info();
  hg::Canvas c(framebuffer(), d.width, d.height, d.swap_bytes);
  c.set_clip_rows(y0, y1);
  if (mode_ == Mode::Compose) paint_compose(c);
  if (mode_ == Mode::Help) paint_help(c);
  if (mode_ == Mode::Page && painter_) painter_(c);
  if (!toast_.empty()) paint_toast(c);
}

// --- composer ---------------------------------------------------------------

void Overlay::open_composer(const std::string& title, const std::string& placeholder, const std::string& footer) {
  mode_ = Mode::Compose;
  title_ = title;
  placeholder_ = placeholder.empty() ? "Type a message" : placeholder;
  footer_ = footer.empty() ? "Enter send  Esc close  Fn+F/X history" : footer;
  history_pos_ = -1;
  refresh();
}

void Overlay::insert(char c) {
  if (mode_ != Mode::Compose) return;
  if (draft_.size() >= kMaxChars) return;
  draft_.insert(draft_.begin() + static_cast<std::ptrdiff_t>(cursor_), c);
  ++cursor_;
  refresh();
}

void Overlay::backspace() {
  if (mode_ != Mode::Compose || cursor_ == 0) return;
  draft_.erase(cursor_ - 1, 1);
  --cursor_;
  refresh();
}

void Overlay::erase_forward() {
  if (mode_ != Mode::Compose || cursor_ >= draft_.size()) return;
  draft_.erase(cursor_, 1);
  refresh();
}

void Overlay::cursor_left() {
  if (mode_ == Mode::Compose && cursor_ > 0) --cursor_, refresh();
}
void Overlay::cursor_right() {
  if (mode_ == Mode::Compose && cursor_ < draft_.size()) ++cursor_, refresh();
}
void Overlay::cursor_home() {
  if (mode_ == Mode::Compose) cursor_ = 0, refresh();
}
void Overlay::cursor_end() {
  if (mode_ == Mode::Compose) cursor_ = draft_.size(), refresh();
}
void Overlay::clear_line() {
  if (mode_ != Mode::Compose) return;
  draft_.clear();
  cursor_ = 0;
  refresh();
}

void Overlay::history_prev() {
  if (mode_ != Mode::Compose || history_.empty()) return;
  if (history_pos_ < 0) {
    stashed_ = draft_;
    history_pos_ = static_cast<int>(history_.size()) - 1;
  } else if (history_pos_ > 0) {
    --history_pos_;
  } else {
    return;
  }
  draft_ = history_[static_cast<size_t>(history_pos_)];
  cursor_ = draft_.size();
  refresh();
}

void Overlay::history_next() {
  if (mode_ != Mode::Compose || history_pos_ < 0) return;
  if (history_pos_ + 1 < static_cast<int>(history_.size())) {
    ++history_pos_;
    draft_ = history_[static_cast<size_t>(history_pos_)];
  } else {
    history_pos_ = -1;
    draft_ = stashed_;
  }
  cursor_ = draft_.size();
  refresh();
}

std::string Overlay::take() {
  std::string out;
  out.swap(draft_);
  if (!out.empty()) {
    if (history_.empty() || history_.back() != out) history_.push_back(out);
    while (history_.size() > 20) history_.pop_front();
  }
  close();
  return out;
}

void Overlay::close() {
  if (mode_ == Mode::None) return;
  mode_ = Mode::None;
  painter_ = nullptr;
  draft_.clear();
  cursor_ = 0;
  history_pos_ = -1;
  repaint_ = true;
}

void Overlay::paint_compose(hg::Canvas& c) {
  const int W = c.width(), H = c.height();
  c.fill_rect(0, 0, W, H, kBg);
  c.fill_rect(0, 0, W, kHeaderH, kBar);
  c.text(kPad, 3, title_, 1, kText);
  const std::string count = std::to_string(draft_.size()) + "/" + std::to_string(kMaxChars);
  c.text(W - kPad - hg::Canvas::text_width(count, 1), 3, count, 1, kDim);
  const int cols = (W - 2 * kPad) / cell_w(kScale);
  const int line_h = hg::Canvas::line_height(kScale) > 16 ? hg::Canvas::line_height(kScale) : 18;
  const int top = kHeaderH + 4, rows_fit = (H - top - kFooterH - 2) / line_h;
  int cur_row = 0, cur_col = 0;
  auto rows = hard_wrap(draft_, cols, cursor_, cur_row, cur_col);
  // Keep the cursor's row in view, as low as it can sit.
  const int first = std::max(0, cur_row - rows_fit + 1);
  for (int r = first; r < static_cast<int>(rows.size()) && r < first + rows_fit; ++r)
    c.text(kPad, top + (r - first) * line_h, rows[static_cast<size_t>(r)], kScale, kText);
  if (draft_.empty())
    c.text(kPad + cell_w(kScale), top, placeholder_, kScale, hg::rgb565(70, 82, 96));
  // The cursor: an accent bar under the cell it stands in.
  const int cx = kPad + cur_col * cell_w(kScale), cy = top + (cur_row - first) * line_h + 7 * kScale + 2;
  c.fill_rect(cx, cy, cell_w(kScale) - kScale, kScale, kAccent);
  c.fill_rect(0, H - kFooterH, W, 1, kFaint);
  c.text(kPad, H - kFooterH + 4, footer_, 1, kDim);
}

// --- page -------------------------------------------------------------------

void Overlay::open_page(Painter painter) {
  painter_ = std::move(painter);
  draft_.clear();
  cursor_ = 0;
  mode_ = Mode::Page;
  refresh();
}

// --- help -------------------------------------------------------------------

void Overlay::open_help(std::string text) {
  if (mode_ == Mode::Compose) return;
  help_ = std::move(text);
  help_first_ = 0;
  mode_ = Mode::Help;
  refresh();
}

void Overlay::help_scroll(int delta) {
  if (mode_ != Mode::Help) return;
  const int lines = static_cast<int>(std::count(help_.begin(), help_.end(), '\n')) + 1;
  help_first_ = std::clamp(help_first_ + delta, 0, std::max(0, lines - 10));
  refresh();
}

void Overlay::paint_help(hg::Canvas& c) {
  const int W = c.width(), H = c.height();
  c.fill_rect(0, 0, W, H, kBg);
  c.fill_rect(0, 0, W, kHeaderH, kBar);
  c.text(kPad, 3, "Keys", 1, kText);
  c.text(W - kPad - hg::Canvas::text_width("Esc back", 1), 3, "Esc back", 1, kDim);
  int line = 0, y = kHeaderH + 3;
  const int lh = hg::Canvas::line_height(1) + 1;
  size_t start = 0;
  while (start <= help_.size() && y + lh <= H) {
    size_t end = help_.find('\n', start);
    if (end == std::string::npos) end = help_.size();
    if (line >= help_first_) {
      const std::string row = help_.substr(start, end - start);
      const size_t tab = row.find('\t');
      if (tab == std::string::npos) {
        c.text(kPad, y, row, 1, kAccent);
      } else {
        c.text(kPad, y, row.substr(0, tab), 1, kText);
        c.text(kPad + 96, y, row.substr(tab + 1), 1, kDim);
      }
      y += lh;
    }
    ++line;
    start = end + 1;
  }
}

// --- toast ------------------------------------------------------------------

void Overlay::toast_rows(int& y0, int& y1) const {
  const int H = info().height;
  y0 = H - 16;
  y1 = H;
}

void Overlay::toast(std::string text, uint32_t now_ms, uint32_t for_ms) {
  toast_ = std::move(text);
  toast_until_ = now_ms + for_ms;
  int y0, y1;
  toast_rows(y0, y1);
  paint(y0, y1);
  panel_.flush(static_cast<uint16_t>(y0), static_cast<uint16_t>(y1));
}

void Overlay::tick(uint32_t now_ms) {
  if (static_cast<int32_t>(now_ms - toast_until_) >= 0) end_toast();
}

void Overlay::end_toast() {
  if (toast_.empty()) return;
  toast_.clear();
  repaint_ = true;  // the core redraws what the toast covered
}

void Overlay::paint_toast(hg::Canvas& c) {
  int y0, y1;
  toast_rows(y0, y1);
  const int W = c.width();
  c.fill_rect(0, y0, W, y1 - y0, kBar);
  c.fill_rect(0, y0, W, 1, kAccent);
  c.text((W - hg::Canvas::text_width(toast_, 1)) / 2, y0 + 4, toast_, 1, kText);
}

}  // namespace cz
