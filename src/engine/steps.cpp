#include "engine/steps.h"
#include <algorithm>
#include <bitset>
#include "core/config.h"

namespace steps {
using Events = std::vector<MAc>;

bool Group(const Events &events, std::vector<Row> &rows) {
  rows.clear();
  std::bitset<256> keys;
  std::bitset<5> buttons;
  size_t window = None;
  for (size_t i=0; i<events.size();) {
    size_t first = i;
    const auto &start = events[first];
    if (start.window) {
      if (start.disabled) return false;
      window = first;
    }
    do {
      if (i == events.size()) return false;
      const auto &a = events[i++];
      if (a.disabled != start.disabled || (i != first+1 && (a.window || a.image))) return false;
      if (a.type == A_KD || a.type == A_KU) {
        if (!a.vk || (a.type == A_KU && !keys[a.vk])) return false;
        keys[a.vk] = a.type == A_KD; // key repeats form a single group
      } else if (a.type == A_MD || a.type == A_MU) {
        if (a.btn >= buttons.size() || buttons[a.btn] == (a.type == A_MD)) return false;
        buttons[a.btn] = a.type == A_MD;
      } else if (a.type == A_MOVE && (a.mDown || a.mUp)) {
        if (a.btn >= buttons.size()) return false;
        if (a.mDown) buttons.set(a.btn);
        if (a.mUp) {
          if (!buttons[a.btn]) return false;
          buttons.reset(a.btn);
        }
      }
    } while (keys.any() || buttons.any());
    if (start.type == A_MOVE && !start.mDown && !start.mUp) {
      while (i < events.size() && events[i].type == A_MOVE &&
             !events[i].mDown && !events[i].mUp && events[i].disabled == start.disabled) ++i;
    }
    rows.push_back({first,i,window,start.disabled});
  }
  return true;
}

bool DisplayRows(const Events &events, std::vector<Row> &rows) {
  if (Group(events,rows)) return true;
  size_t window=rows.empty()?None:rows.back().window;
  size_t first=rows.empty()?0:rows.back().end;
  for (size_t i=first;i<events.size();++i) {
    if (events[i].window) window=i;
    rows.push_back({i,i+1,window,events[i].disabled,true});
  }
  return false;
}

bool ChangeRow(Events &events, size_t &index, Change change) {
  std::vector<Row> rows;
  if (!Group(events,rows) || index >= rows.size()) return false;
  auto r = rows[index];
  if (events[r.first].window) return false; // never implicitly retarget a section
  auto first = events.begin()+r.first, end = events.begin()+r.end;
  size_t focus = r.first;
  switch (change) {
  case Change::Toggle:
    for (auto it=first; it!=end; ++it) it->disabled = !r.disabled;
    break;
  case Change::Remove:
    events.erase(first,end);
    break;
  case Change::Duplicate: {
    if (events.size()+r.end-r.first > 100000) return false;
    Events copy(first,end);
    events.insert(end,copy.begin(),copy.end());
    focus = r.end;
    break;
  }
  case Change::Earlier:
    if (!index || events[rows[index-1].first].window) return false;
    focus = rows[index-1].first;
    std::rotate(events.begin()+focus,first,end);
    break;
  case Change::Later:
    if (index+1 == rows.size() || events[r.end].window) return false;
    focus += rows[index+1].end - r.end;
    std::rotate(first,end,events.begin()+rows[index+1].end);
    break;
  }
  if (!Group(events,rows)) return false;
  index = 0;
  while (index+1 < rows.size() && rows[index].end <= focus) ++index;
  return true;
}

bool Range(const Events &events, size_t index, bool single, Row &range) {
  std::vector<Row> rows;
  if (!Group(events,rows) || index >= rows.size() || rows[index].disabled) return false;
  range = rows[index];
  if (!single) range.end = events.size();
  return true;
}
static void Push(std::deque<std::string> &stack, std::string snapshot) {
  size_t bytes = snapshot.size();
  for (auto &entry : stack) bytes += entry.size();
  stack.push_back(std::move(snapshot));
  while (stack.size() > 32 || bytes > 32*1024*1024) {
    bytes -= stack.front().size();
    stack.pop_front();
  }
}

bool History::Apply(const Events &events, bool *modified) {
  std::string previous;
  if (!Engine_EditEvents(events,previous)) return false;
  if (modified) *modified = !previous.empty();
  if (previous.empty()) return true;
  Push(undo,std::move(previous));
  redo.clear();
  return true;
}

bool History::Restore(bool forward) {
  auto &from = forward ? redo : undo;
  std::string current;
  // Step history must not undo independent playback menu changes.
  const int speed=g_cfg.speed, loops=g_cfg.loops, continuous=g_cfg.continuous;
  const auto custom=g_cfg.speedCustom;
  if (from.empty() || !Engine_Snapshot(current) || !Engine_FromJson(from.back(),true)) return false;
  g_cfg.speed=speed;
  g_cfg.speedCustom=custom;
  g_cfg.loops=loops;
  g_cfg.continuous=continuous;
  from.pop_back();
  Push(forward ? undo : redo,std::move(current));
  return true;
}
} // namespace steps
