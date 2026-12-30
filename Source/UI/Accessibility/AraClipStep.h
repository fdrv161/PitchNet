#pragma once

namespace AccessibilityUI
{
struct AraClipStepResult
{
    enum class Outcome { Empty, Single, AtFirst, AtLast, Switched };
    int targetIndex = -1;
    Outcome outcome = Outcome::Empty;
};

constexpr AraClipStepResult computeAraClipStep(int count, int currentIndex, int direction)
{
    using Outcome = AraClipStepResult::Outcome;
    if (count <= 0)
        return {};
    if (currentIndex < 0 || currentIndex >= count)
        return {direction < 0 ? count - 1 : 0, Outcome::Switched};
    if (count == 1)
        return {0, Outcome::Single};
    if (direction < 0 && currentIndex == 0)
        return {0, Outcome::AtFirst};
    if (direction >= 0 && currentIndex == count - 1)
        return {currentIndex, Outcome::AtLast};
    return {currentIndex + (direction < 0 ? -1 : 1), Outcome::Switched};
}
} // namespace AccessibilityUI
