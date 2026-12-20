#pragma once

#include <GameDefinitions/Render.h>
#include <memory>

namespace bg3se::projected_clip_surface { struct Surface; }

BEGIN_NS(dx11_visual_clip)

bool IsAvailable();
bool SupportsSurface(std::shared_ptr<projected_clip_surface::Surface const> const& surface, float bias);
std::array<uint64_t, 7> Counts();

END_NS()
