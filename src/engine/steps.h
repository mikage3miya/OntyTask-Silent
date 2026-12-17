#pragma once
#include "engine/engine.h"
#include <deque>

namespace steps {
constexpr size_t None = static_cast<size_t>(-1);
struct Row {
  size_t first, end, window; // half-open raw event interval, previous window event
  bool disabled;
  bool raw = false;
};

enum class Change { Remove, Duplicate, Earlier, Later, Toggle };

// Rows never split a chord, held mouse button or recorded path.
bool Group(const std::vector<MAc> &events, std::vector<Row> &rows);
// False means read-only. Preserve complete groups and expose the remaining events.
bool DisplayRows(const std::vector<MAc> &events, std::vector<Row> &rows);
void TrimStopModifiers(std::vector<MAc> &events, int mods);
bool ChangeRow(std::vector<MAc> &events, size_t &index, Change change);
bool Range(const std::vector<MAc> &events, size_t index, bool single, Row &range);

struct History {
  std::deque<std::string> undo, redo;
  bool Apply(const std::vector<MAc> &events, bool *modified = nullptr);
  bool Restore(bool forward);
};
} // namespace steps
