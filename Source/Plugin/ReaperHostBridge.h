#pragma once

#include "../JuceHeader.h"
#include "ReaperCursorTracker.h"
#include <atomic>

class ReaperHostBridge final : public juce::VST3ClientExtensions {
public:
  void setIHostApplication(Steinberg::FUnknown* host) override;
  bool isAvailable() const noexcept;
  std::optional<ReaperCursorTracker::TransportSnapshot> queryTransport() const noexcept;

private:
  struct ApiTable {
    double (*getCursorPosition)() = nullptr;
    double (*getPlayPosition)() = nullptr;
    int (*getPlayState)() = nullptr;

    bool complete() const noexcept {
      return getCursorPosition && getPlayPosition && getPlayState;
    }
  };

  mutable juce::SpinLock lock_;
  ApiTable api_;
  std::atomic<bool> hasApi_{false};
};
