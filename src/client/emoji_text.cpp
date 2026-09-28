#include "emoji_text.h"

#include "emoji_store.h"


namespace hb::client::emoji_text
{

	bool is_shortcode_char(char character)
	{
		return (character >= 'a' && character <= 'z') || (character >= '0' && character <= '9')
		       || character == '_';
	}

	bool next_token(std::string_view text, std::size_t from, span& found)
	{
		for (std::size_t at = from; at < text.size(); ++at)
		{
			if (text[at] != shortcode_delimiter)
			{
				continue;
			}
			// a token is ':' + at least one shortcode character + ':', and the shortcode has to be one the
			// data file actually declares - anything else is ordinary text and stays visible as typed
			std::size_t scan = at + 1;
			while (scan < text.size() && is_shortcode_char(text[scan]))
			{
				++scan;
			}
			if (scan == at + 1 || scan >= text.size() || text[scan] != shortcode_delimiter)
			{
				continue;
			}
			const int codepoint = emoji_store::codepoint_for(text.substr(at + 1, scan - at - 1));
			if (codepoint == 0)
			{
				continue;
			}
			found = span{at, scan + 1 - at, codepoint};
			return true;
		}
		return false;
	}

	void split(std::string_view text, std::vector<span>& out)
	{
		out.clear();
		std::size_t at = 0;
		span token;
		while (at < text.size() && next_token(text, at, token))
		{
			if (token.begin > at)
			{
				out.push_back(span{at, token.begin - at, 0});
			}
			out.push_back(token);
			at = token.begin + token.length;
		}
		if (at < text.size())
		{
			out.push_back(span{at, text.size() - at, 0});
		}
	}

	int measure(const font& body, const font& emoji_face, std::string_view text)
	{
		int width = 0;
		std::size_t at = 0;
		span token;
		while (at < text.size() && next_token(text, at, token))
		{
			width += body.measure_text(text.substr(at, token.begin - at));
			width += emoji_face.measure_emoji(token.codepoint);
			at = token.begin + token.length;
		}
		return width + body.measure_text(text.substr(at));
	}

	void draw_shadowed(renderer& target, font& body, font& emoji_face, std::string_view text, int x, int y,
	                   const color& ink, const color& shadow)
	{
		draw_shadowed_scaled(target, body, emoji_face, text, static_cast<float>(x), static_cast<float>(y),
		                     1.0f, ink, shadow);
	}

	void draw_shadowed_scaled(renderer& target, font& body, font& emoji_face, std::string_view text, float x,
	                          float y, float scale, const color& ink, const color& shadow)
	{
		float pen = x;
		std::size_t at = 0;
		span token;
		while (at < text.size() && next_token(text, at, token))
		{
			const std::string_view lead = text.substr(at, token.begin - at);
			if (!lead.empty())
			{
				body.draw_text_scaled_shadowed(target, lead, pen, y, scale, ink, shadow);
				pen += static_cast<float>(body.measure_text(lead)) * scale;
			}
			// no shadow pass and no tint - an emoji is a painted, multi-layer picture carrying its own
			// palette, so the only thing a caller may vary is how far it has faded
			emoji_face.draw_emoji_scaled(target, token.codepoint, pen, y, scale, ink.a);
			pen += static_cast<float>(emoji_face.measure_emoji(token.codepoint)) * scale;
			at = token.begin + token.length;
		}
		const std::string_view tail = text.substr(at);
		if (!tail.empty())
		{
			body.draw_text_scaled_shadowed(target, tail, pen, y, scale, ink, shadow);
		}
	}

	std::vector<std::string> wrap(const font& body, const font& emoji_face, std::string_view text,
	                              int max_width)
	{
		return wrap_hanging(body, emoji_face, text, max_width, max_width);
	}

	std::vector<std::string> wrap_hanging(const font& body, const font& emoji_face, std::string_view text,
	                                      int first_width, int continuation_width)
	{
		return wrap_text_measured(text, first_width, continuation_width,
		                          [&body, &emoji_face](std::string_view candidate)
		                          { return measure(body, emoji_face, candidate); });
	}

	std::size_t previous_edit_index(std::string_view text, std::size_t index)
	{
		if (index == 0)
		{
			return 0;
		}
		std::size_t at = 0;
		span token;
		while (at < text.size() && next_token(text, at, token))
		{
			if (token.begin + token.length == index)
			{
				return token.begin;
			}
			if (token.begin >= index)
			{
				break; // every later token starts past the caret
			}
			at = token.begin + token.length;
		}
		return index - 1;
	}

	std::size_t next_edit_index(std::string_view text, std::size_t index)
	{
		if (index >= text.size())
		{
			return text.size();
		}
		span token;
		if (next_token(text, index, token) && token.begin == index)
		{
			return token.begin + token.length;
		}
		return index + 1;
	}

	bool token_ends_at(std::string_view text, std::size_t index)
	{
		if (index == 0)
		{
			return false;
		}
		std::size_t at = 0;
		span token;
		while (at < text.size() && next_token(text, at, token))
		{
			if (token.begin + token.length == index)
			{
				return true;
			}
			if (token.begin >= index)
			{
				break;
			}
			at = token.begin + token.length;
		}
		return false;
	}

} // namespace hb::client::emoji_text
