#pragma once

namespace anim
{
	constexpr float default_seconds = 0.15f;

	struct state
	{
		float hover = 0.0f;
		float select = 0.0f;
	};

	struct fade
	{
		float hover;
		float select;
	};

	float approach(float current, float target, float step);

	float ease(float t);

	float toward(float& progress, bool active, float seconds = default_seconds);

	fade advance(state& s, bool hovered, bool selected, float seconds = default_seconds);
}
