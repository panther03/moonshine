#pragma once
namespace MenuSubtitleTitle {
enum { Width = 192, Height = 24, Bytes = 32 + Width * Height };
void copy(void *destination, void *workspace);
}
