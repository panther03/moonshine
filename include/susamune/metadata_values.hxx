#pragma once
#include <Dolphin/types.h>
class TMario;
namespace MetadataValues {
struct Extra {
    float direction, gain, height, slope, water, hover;
    u32 action;
    u16 floor;
    bool moving, ground, fludd;
};
// Bits follow the field order used by label() and format().
Extra read(const TMario *, u32 quarterFrame, unsigned visible = 0xffu);
void reset();
void format(char *, u32, unsigned field, const Extra &, int precision = -1);
const char *label(unsigned field, bool longLabel);
}
