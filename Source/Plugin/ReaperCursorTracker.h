#pragma once

#include <cmath>
#include <cstdint>
#include <optional>

class ReaperCursorTracker {
public:
  struct TransportSnapshot {
    int playState = 0;
    double editCursor = 0.0;
    double playPosition = 0.0;

    bool isRunning() const noexcept { return (playState & (1 | 4)) != 0; }
    bool isPaused() const noexcept { return !isRunning() && (playState & 2) != 0; }
  };

  void reset() noexcept {
    lastPlayState_ = 0;
    hasObserved_ = false;
    haltEditCursor_.reset();
    editCursorMovedWhilePaused_ = false;
  }

  void observe(const TransportSnapshot& snapshot) noexcept {
    if (!snapshot.isPaused()) {
      haltEditCursor_.reset();
      editCursorMovedWhilePaused_ = false;
    } else if (std::isfinite(snapshot.editCursor)) {
      if (haltEditCursor_) {
        if (std::abs(snapshot.editCursor - *haltEditCursor_) > 1.0e-6)
          editCursorMovedWhilePaused_ = true;
      } else if (!hasObserved_ || !TransportSnapshot{lastPlayState_}.isPaused()) {
        haltEditCursor_ = snapshot.editCursor;
      }
    }
    lastPlayState_ = snapshot.playState;
    hasObserved_ = true;
  }

  std::optional<double> resolveHostSeconds(const TransportSnapshot& snapshot) const noexcept {
    if (snapshot.isRunning())
      return std::isfinite(snapshot.playPosition) ? std::optional<double>(snapshot.playPosition) : std::nullopt;

    if (snapshot.isPaused()) {
      if (std::isfinite(snapshot.editCursor) &&
          (editCursorMovedWhilePaused_ ||
           (haltEditCursor_ && std::abs(snapshot.editCursor - *haltEditCursor_) > 1.0e-6)))
        return snapshot.editCursor;
      if (std::isfinite(snapshot.playPosition))
        return snapshot.playPosition;
    }
    return std::isfinite(snapshot.editCursor) ? std::optional<double>(snapshot.editCursor) : std::nullopt;
  }

private:
  int lastPlayState_ = 0;
  bool hasObserved_ = false;
  std::optional<double> haltEditCursor_;
  bool editCursorMovedWhilePaused_ = false;
};
