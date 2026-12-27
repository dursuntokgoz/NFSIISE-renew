#pragma once

namespace nfs::game {

constexpr float WIDESCREEN_MAX_ASPECT = 2.4F;

/* Aspect used for full-screen Hor+ widescreen mode, supporting 16:9, 16:10,
 * 20:9 mobile and 21:9 ultrawide displays (clamped to 2.4:1). */
float widescreenEffectiveAspect(float windowWidth, float windowHeight);

/* Horizontal projection factor that keeps square pixels when a game frame
 * rendered in a 4:3 logical space is stretched to the effective widescreen
 * aspect. */
float widescreenProjectionScale(float windowWidth, float windowHeight);

}
