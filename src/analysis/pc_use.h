#pragma once
#include "model/trace.h"

#include <string>
#include <utility>
#include <vector>

// Which of the graphics cards and screens of the PC a program used. A capture describes all of them, and the ones that
// mattered are deduced from what the program did.
namespace kprof
{
struct AdapterUse
{
    uint64_t adapter = 0;                       // as in GpuEngine
    double share = 1;                           // of the GPU time of the program on all the cards
    bool byWork = true;                         // false if it is only known that the program had its video memory there
};
// The one with most work first. Cards with hardly any work are left out: Windows sometimes copies pictures between cards.
std::vector<AdapterUse> adaptersOf(const Trace& trace, uint32_t process);

struct CardUse
{
    const GraphicsAdapter* card = nullptr;      // in Trace::pc
    AdapterUse use;
};
std::vector<CardUse> cardsOf(const Trace& trace, uint32_t process);         // empty if it is not known
const GraphicsAdapter* cardNamed(const Trace& trace, uint64_t adapter);     // nullptr if it is not known

// The screen where a program was, in Trace::pc. nullptr if it was on several or it is not known.
const Screen* screenOf(const Trace& trace, uint32_t process);

// Trace::environment ready to be shown, with the graphics card and the screen that the program used instead of the
// first ones that Windows lists. process: kNoIndex if there is no program to choose them by.
std::vector<std::pair<std::string, std::string>> pcSettings(const Trace& trace, uint32_t process);
}
