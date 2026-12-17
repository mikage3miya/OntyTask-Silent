#pragma once
#include <array>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace json { struct Js; }

namespace images {
using Point = std::array<int, 2>;
struct Metadata {
  std::wstring id, name, category, sha256;
  int revision = 0, width = 0, height = 0, dpi = 96;
  int threshold = 900; // thousandths
  Point click{};
};
using Index = std::map<std::wstring, Metadata>;
struct Template {
  Metadata meta;
  std::vector<unsigned char> bgra;
};

enum class Action { Click, WaitAppear, WaitDisappear };
// The enclosing event carries the delay. Window context comes from the preceding
// window action, never from an HWND or coordinates persisted in a template.
struct Step {
  Action action = Action::Click;
  std::wstring id;
  std::array<int, 4> roi{}; // x, y, width, height at the window action's DPI
  std::optional<Point> click;
  int threshold = 0; // zero only in memory: inherit
  int timeout = 5000;
  std::shared_ptr<const Template> resource;
};

bool ReadStep(json::Js &j, Step &step);
std::string WriteStep(const Step &step);

enum class Result { Ok, Invalid, Missing, Corrupt, Limit, WriteFailed };
class Library {
  // One immutable index snapshot per preflight. Never cache across file loads.
  Index entries;
  std::map<std::wstring, std::shared_ptr<const Template>> cache;
  size_t pixels = 0;
  bool loaded = false;
public:
  Result Resolve(Step &step, unsigned windowDpi);
  static Result List(Index &index);
  // New entries require revision 0. Updates require the current revision.
  // With no PNG, only edit metadata. A new PNG gets a content-addressed name.
  static Result Publish(Metadata &meta, const std::string *png = nullptr);
  static Result RestorePrevious();
};
} // namespace images
