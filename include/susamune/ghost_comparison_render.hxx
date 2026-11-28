#pragma once
#include "susamune/ghost_comparison.hxx"
#include "susamune/ghost_visual_provider.hxx"

namespace Ghost {
bool renderComparedPose(const GhostComparison::Sample &, GhostVisualProvider::Frame &);
}
