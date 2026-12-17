#pragma once
#include <memory>
#include <windows.h>

struct WindowTarget;

namespace images {
struct Step;
enum class Outcome { Success, Stopped, TargetLost, IdentityChanged, Timeout, Ambiguous, InvalidFrame, Appearance };

// Owns only the current playback's scratch buffers. No capture until Run.
class Playback {
  struct Buffers;
  std::unique_ptr<Buffers> buffers;
public:
  Playback();
  ~Playback();
  using Cancelled = bool (*)();
  using Click = bool (*)(POINT client, POINT screen, ULONGLONG deadline);
  Outcome Run(const Step &step, HWND window, const WindowTarget &rule, UINT dpi,
              Cancelled cancelled, Click click);
};
} // namespace images
