#include <std_include.hpp>

#include "anim.hpp"

namespace anim
{
	float approach(const float current, const float target, const float step)
	{
		return current < target ? std::min(current + step, target) : std::max(current - step, target);
	}

	float ease(const float t)
	{
		const auto x = std::clamp(t, 0.0f, 1.0f);
		return x * x * (3.0f - 2.0f * x);
	}

	float toward(float& progress, const bool active, const float seconds)
	{
		const float step = seconds > 0.0f ? ImGui::GetIO().DeltaTime / seconds : 1.0f;

		progress = approach(progress, active ? 1.0f : 0.0f, step);
		return ease(progress);
	}

	fade advance(state& s, const bool hovered, const bool selected, const float seconds)
	{
		return { toward(s.hover, hovered, seconds), toward(s.select, selected, seconds) };
	}
}
