#include "ReaperHostBridge.h"

#if JUCE_WINDOWS
namespace {
// Only the leading COM slots are needed; JUCE forward-declares FUnknown.
struct UnknownABI {
  virtual std::int32_t __stdcall queryInterface(const std::uint8_t* iid, void** object) = 0;
  virtual std::uint32_t __stdcall addRef() = 0;
  virtual std::uint32_t __stdcall release() = 0;
};

struct IReaperHostApplication : UnknownABI {
  virtual void* __stdcall getReaperApi(const char* name) = 0;
};

constexpr std::uint8_t reaperIID[] = {
    0x36, 0x5E, 0x65, 0x79, 0xEE, 0x77, 0x67, 0x42,
    0xA5, 0x73, 0xFE, 0xF7, 0x49, 0x12, 0xC2, 0x7C};
} // namespace
#endif

void ReaperHostBridge::setIHostApplication(Steinberg::FUnknown* host) {
  ApiTable next;
#if JUCE_WINDOWS
  void* object = nullptr;
  if (host && reinterpret_cast<UnknownABI*>(host)->queryInterface(reaperIID, &object) == 0 && object) {
    auto* reaper = static_cast<IReaperHostApplication*>(object);
    next.getCursorPosition = reinterpret_cast<decltype(next.getCursorPosition)>(reaper->getReaperApi("GetCursorPosition"));
    next.getPlayPosition = reinterpret_cast<decltype(next.getPlayPosition)>(reaper->getReaperApi("GetPlayPosition"));
    next.getPlayState = reinterpret_cast<decltype(next.getPlayState)>(reaper->getReaperApi("GetPlayState"));
    reaper->release();
  }
#else
  juce::ignoreUnused(host);
#endif
  const juce::SpinLock::ScopedLockType guard(lock_);
  api_ = next;
  hasApi_.store(next.complete(), std::memory_order_release);
}

bool ReaperHostBridge::isAvailable() const noexcept {
  return hasApi_.load(std::memory_order_acquire);
}

std::optional<ReaperCursorTracker::TransportSnapshot> ReaperHostBridge::queryTransport() const noexcept {
  JUCE_ASSERT_MESSAGE_THREAD
  if (!isAvailable())
    return std::nullopt;

  ApiTable api;
  {
    const juce::SpinLock::ScopedLockType guard(lock_);
    api = api_;
  }
  if (!api.complete())
    return std::nullopt;

  const ReaperCursorTracker::TransportSnapshot snapshot{
      api.getPlayState(), api.getCursorPosition(), api.getPlayPosition()};
  if (!std::isfinite(snapshot.editCursor) || !std::isfinite(snapshot.playPosition))
    return std::nullopt;
  return snapshot;
}
