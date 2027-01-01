#pragma once
#include "gui/views/result_card.h"

#include <cstdint>
#include <memory>

struct ImDrawList;

// How the image of the result looks. All sizes are in pixels of the image, so it does not depend on the window or on the scale of the screen.
namespace kprof::gui
{
constexpr float kCardWidth = 1200;
// The height of the image. Needs an ImGui context with the fonts of the program, inside a frame.
float cardHeight(const ResultCard& card);
// The drawing, from 0, 0, for Renderer::render. It has no background: render it over palette().surface.
struct CardList
{
    struct Deleter { void operator()(ImDrawList* list) const; };
    std::unique_ptr<ImDrawList, Deleter> list;
    uint32_t height = 0;
};
CardList drawCard(const ResultCard& card);

// Splits the text into at most `most` lines that fit, with an ellipsis if something is left out.
std::vector<std::string> cardLines(ImFont* font, float size, std::string_view text, float width, size_t most);
}
