#include <std_include.hpp>

#include "text_fit.hpp"

#include <utils/imgui/draw.hpp>

namespace text_fit
{
	namespace
	{
		constexpr float size_step = 0.5f;

		float resolve_min_size(const float base_size, const float min_size)
		{
			const auto floor_size = std::min(base_size, default_min_font_size);
			if (min_size <= 0.0f)
			{
				const auto scaled = std::floor(base_size * default_min_scale / size_step) * size_step;
				return std::max(floor_size, scaled);
			}

			return std::clamp(min_size, floor_size, base_size);
		}

		void drop_last_utf8_codepoint(std::string_view& view)
		{
			while (!view.empty() && (static_cast<unsigned char>(view.back()) & 0xC0) == 0x80)
			{
				view.remove_suffix(1);
			}

			if (!view.empty())
			{
				view.remove_suffix(1);
			}
		}

		void trim_trailing_spaces(std::string_view& view)
		{
			while (!view.empty() && (view.back() == ' ' || view.back() == '\t'))
			{
				view.remove_suffix(1);
			}
		}

		struct wrap_attempt
		{
			bool clean_fit = false;
			std::vector<std::string> lines;
		};

		wrap_attempt try_wrap(const fonts::font_type font, const float size, const std::string_view text,
			const float max_width, const size_t max_lines, const bool abort_on_overflow)
		{
			wrap_attempt result{};
			bool overflowed = false;

			size_t para_start = 0;
			while (para_start <= text.size())
			{
				auto para_end = text.find('\n', para_start);
				if (para_end == std::string_view::npos)
				{
					para_end = text.size();
				}

				auto paragraph = text.substr(para_start, para_end - para_start);
				if (!paragraph.empty() && paragraph.back() == '\r')
				{
					paragraph.remove_suffix(1);
				}

				std::string current_line;
				size_t pos = 0;
				while (pos < paragraph.size())
				{
					while (pos < paragraph.size() && (paragraph[pos] == ' ' || paragraph[pos] == '\t'))
					{
						++pos;
					}

					if (pos >= paragraph.size())
					{
						break;
					}

					const auto word_start = pos;
					while (pos < paragraph.size() && paragraph[pos] != ' ' && paragraph[pos] != '\t')
					{
						++pos;
					}

					const auto word = paragraph.substr(word_start, pos - word_start);
					if (draw::text_size(font, size, word).x > max_width)
					{
						overflowed = true;
						if (abort_on_overflow)
						{
							return result;
						}
					}

					if (current_line.empty())
					{
						current_line.assign(word);
					}
					else
					{
						std::string candidate;
						candidate.reserve(current_line.size() + 1 + word.size());
						candidate.append(current_line);
						candidate.push_back(' ');
						candidate.append(word);

						if (draw::text_size(font, size, candidate).x <= max_width)
						{
							current_line = std::move(candidate);
						}
						else
						{
							result.lines.push_back(std::move(current_line));
							if (abort_on_overflow && max_lines > 0 && result.lines.size() >= max_lines)
							{
								return result;
							}
							current_line.assign(word);
						}
					}
				}

				if (!current_line.empty() || paragraph.empty())
				{
					result.lines.push_back(std::move(current_line));
					if (abort_on_overflow && max_lines > 0 && result.lines.size() > max_lines)
					{
						return result;
					}
				}

				if (para_end == text.size())
				{
					break;
				}

				para_start = para_end + 1;
			}

			result.clean_fit = !overflowed && (max_lines == 0 || result.lines.size() <= max_lines);
			return result;
		}

		wrapped_text finalize_wrapped(const fonts::font_type font, const float font_size,
			std::vector<std::string> lines, const float line_height_factor, const bool truncated)
		{
			wrapped_text layout{};
			layout.font_size = font_size;
			layout.line_height = std::ceil(font_size * line_height_factor);
			layout.truncated = truncated;

			for (const auto& line : lines)
			{
				layout.width = std::max(layout.width, draw::text_size(font, font_size, line).x);
			}

			if (!lines.empty())
			{
				layout.height = static_cast<float>(lines.size() - 1) * layout.line_height + font_size;
			}

			layout.lines = std::move(lines);
			return layout;
		}
	}

	std::string ellipsis_truncate(const fonts::font_type font, const float size,
		const std::string_view text, const float max_width)
	{
		if (text.empty() || max_width <= 0.0f)
		{
			return {};
		}

		if (draw::text_size(font, size, text).x <= max_width)
		{
			return std::string{ text };
		}

		auto head = text;
		while (!head.empty() && draw::text_size(font, size, std::format("{}...", head)).x > max_width)
		{
			drop_last_utf8_codepoint(head);
		}

		trim_trailing_spaces(head);
		if (head.empty() && draw::text_size(font, size, "...").x > max_width)
		{
			return {};
		}

		return std::format("{}...", head);
	}

	fitted_line fit_line(const fonts::font_type font, const float base_size, const std::string_view text,
		const float max_width, const float min_size)
	{
		if (text.empty())
		{
			return { {}, base_size, {}, false };
		}

		if (max_width <= 0.0f)
		{
			return { {}, base_size, {}, true };
		}

		const auto base_dims = draw::text_size(font, base_size, text);
		if (base_dims.x <= max_width)
		{
			return { std::string{ text }, base_size, base_dims, false };
		}

		const auto min_s = resolve_min_size(base_size, min_size);
		auto candidate = std::floor((base_size * (max_width / base_dims.x)) / size_step) * size_step;
		candidate = std::clamp(candidate, min_s, base_size);

		auto dims = draw::text_size(font, candidate, text);
		if (dims.x <= max_width)
		{
			while (candidate + size_step <= base_size)
			{
				const auto next_size = candidate + size_step;
				const auto next_dims = draw::text_size(font, next_size, text);
				if (next_dims.x > max_width)
				{
					break;
				}
				candidate = next_size;
				dims = next_dims;
			}

			return { std::string{ text }, candidate, dims, false };
		}

		while (candidate > min_s)
		{
			candidate = std::max(min_s, candidate - size_step);
			dims = draw::text_size(font, candidate, text);
			if (dims.x <= max_width)
			{
				return { std::string{ text }, candidate, dims, false };
			}
		}

		auto shortened = ellipsis_truncate(font, min_s, text, max_width);
		const auto shortened_dims = draw::text_size(font, min_s, shortened);
		return { std::move(shortened), min_s, shortened_dims, true };
	}

	fitted_line draw_line(const fonts::font_type font, const float base_size, const ImVec2 pos,
		const float max_width, const ImU32 color, const std::string_view text, const float min_size)
	{
		auto fitted = fit_line(font, base_size, text, max_width, min_size);
		if (!fitted.text.empty())
		{
			draw::text(font, fitted.font_size, pos, color, fitted.text);
		}
		return fitted;
	}

	fitted_line draw_line_centered_y(const fonts::font_type font, const float base_size, const float x,
		const float center_y, const float max_width, const ImU32 color, const std::string_view text,
		const float min_size)
	{
		auto fitted = fit_line(font, base_size, text, max_width, min_size);
		if (!fitted.text.empty())
		{
			draw::text_centered_y(font, fitted.font_size, x, center_y, color, fitted.text);
		}
		return fitted;
	}

	fitted_line draw_line_centered(const fonts::font_type font, const float base_size, const float x,
		const float center_y, const float max_width, const ImU32 color, const std::string_view text,
		const float min_size)
	{
		auto fitted = fit_line(font, base_size, text, max_width, min_size);
		if (!fitted.text.empty())
		{
			const auto draw_x = std::floor(x + (max_width - fitted.size.x) * 0.5f);
			draw::text_centered_y(font, fitted.font_size, draw_x, center_y, color, fitted.text);
		}
		return fitted;
	}

	fitted_line draw_line_right_centered_y(const fonts::font_type font, const float base_size, const float right_x,
		const float center_y, const float max_width, const ImU32 color, const std::string_view text,
		const float min_size)
	{
		auto fitted = fit_line(font, base_size, text, max_width, min_size);
		if (!fitted.text.empty())
		{
			draw::text_centered_y(font, fitted.font_size, std::floor(right_x - fitted.size.x), center_y, color, fitted.text);
		}
		return fitted;
	}

	wrapped_text measure_wrapped(const fonts::font_type font, const float base_size, const std::string_view text,
		const float max_width, const size_t max_lines, const float min_size, const float line_height_factor)
	{
		if (text.empty())
		{
			return finalize_wrapped(font, base_size, {}, line_height_factor, false);
		}

		if (max_width <= 0.0f)
		{
			return finalize_wrapped(font, base_size, {}, line_height_factor, true);
		}

		if (auto attempt = try_wrap(font, base_size, text, max_width, max_lines, true); attempt.clean_fit)
		{
			return finalize_wrapped(font, base_size, std::move(attempt.lines), line_height_factor, false);
		}

		const auto min_s = resolve_min_size(base_size, min_size);
		for (auto size = base_size - size_step; size >= min_s; size -= size_step)
		{
			if (auto attempt = try_wrap(font, size, text, max_width, max_lines, true); attempt.clean_fit)
			{
				return finalize_wrapped(font, size, std::move(attempt.lines), line_height_factor, false);
			}
		}

		auto fallback = try_wrap(font, min_s, text, max_width, max_lines, false);
		bool truncated = false;

		if (max_lines > 0 && fallback.lines.size() > max_lines)
		{
			std::string tail = fallback.lines[max_lines - 1];
			for (size_t i = max_lines; i < fallback.lines.size(); ++i)
			{
				if (!fallback.lines[i].empty())
				{
					if (!tail.empty())
					{
						tail.push_back(' ');
					}
					tail.append(fallback.lines[i]);
				}
			}

			fallback.lines.resize(max_lines);
			fallback.lines.back() = ellipsis_truncate(font, min_s, tail, max_width);
			truncated = true;
		}

		for (auto& line : fallback.lines)
		{
			if (draw::text_size(font, min_s, line).x > max_width)
			{
				line = ellipsis_truncate(font, min_s, line, max_width);
				truncated = true;
			}
		}

		return finalize_wrapped(font, min_s, std::move(fallback.lines), line_height_factor, truncated);
	}

	void draw_wrapped(const fonts::font_type font, const wrapped_text& layout, const ImVec2 pos, const ImU32 color)
	{
		for (size_t i = 0; i < layout.lines.size(); ++i)
		{
			if (!layout.lines[i].empty())
			{
				draw::text(font, layout.font_size,
					{ pos.x, pos.y + static_cast<float>(i) * layout.line_height }, color, layout.lines[i]);
			}
		}
	}

	void draw_wrapped_centered_y(const fonts::font_type font, const wrapped_text& layout,
		const float x, const float center_y, const ImU32 color)
	{
		if (layout.lines.empty())
		{
			return;
		}

		const auto top_y = center_y - layout.height * 0.5f;
		draw_wrapped(font, layout, { x, top_y }, color);
	}

	wrapped_text draw_wrapped(const fonts::font_type font, const float base_size, const ImVec2 pos,
		const float max_width, const ImU32 color, const std::string_view text, const size_t max_lines,
		const float min_size, const float line_height_factor)
	{
		auto layout = measure_wrapped(font, base_size, text, max_width, max_lines, min_size, line_height_factor);
		draw_wrapped(font, layout, pos, color);
		return layout;
	}

	void tooltip_if_truncated(const bool truncated, const ImVec2 min, const ImVec2 max,
		const std::string_view full_text, const float wrap_width)
	{
		if (!truncated || full_text.empty())
		{
			return;
		}

		if (ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(min, max))
		{
			ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, { 10.0f, 8.0f });
			ImGui::BeginTooltip();
			ImGui::PushTextWrapPos(std::max(120.0f, wrap_width));
			ImGui::TextUnformatted(full_text.data(), full_text.data() + full_text.size());
			ImGui::PopTextWrapPos();
			ImGui::EndTooltip();
			ImGui::PopStyleVar();
		}
	}
}
