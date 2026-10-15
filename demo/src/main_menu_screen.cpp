// LINK-TIME REPLACEMENT for src/client/main_menu_screen.cpp (HB-0568): the demo has no account, login or character
// select. The splash -> loading flow lands here, waits for the in-exe world to boot, takes a ticket through the demo's
// login link and enters the world as character select would. Leaving the world comes back here and goes to exit.

#include "main_menu_screen.h"

#include "login_link.h"
#include "world_host.h"
#include "vault/vault.h"

#include "exit_screen.h"
#include "in_game_screen.h"
#include "lang.h"
#include "overlay.h"
#include "screen_manager.h"

#include "shared/util/log.h"
#include "shared/util/version.h"

#include <SDL3/SDL_video.h>

#include <nlohmann/json.hpp>

#include <exception>
#include <filesystem>
#include <format>
#include <fstream>
#include <memory>
#include <optional>
#include <string>

namespace hb::client
{

	namespace
	{
		// ENTER ONCE: the demo enters the world once per run. Leaving it ends the run (exit screen), since the world's
		// saves are discarded (volatile persistence) and a second entry would read the character as it was created.
		bool world_entered = false;
		// The enter-game step in flight; reset on every way out, so its socket closes before Winsock is shut down.
		std::unique_ptr<hb::demo::login_link> entering;
		// The wait and failure notice: the client's own modal overlay. The header is the real menu's, so it lives here.
		std::unique_ptr<overlay> notice;
		bool failure_shown = false; // a failure notice is up, waiting for the player
		bool leaving = false;       // the failure notice was dismissed: go to the exit screen

		// The player-seen reason for a refused preload, as character select words a refused enter-game.
		[[nodiscard]] std::string_view preload_failure_id(hb::shared::net::preload_result result)
		{
			using preload = hb::shared::net::preload_result;
			switch (result)
			{
			case preload::position_invalid:
				return "entergame.failed_position";
			case preload::world_full:
				return "entergame.failed_world_full";
			case preload::already_in_game:
				return "entergame.failed_already_in_game";
			case preload::ok:
			case preload::character_not_found:
			case preload::server_error:
			default:
				return "entergame.failed_unknown";
			}
		}
		constexpr std::string_view lang_entry = "demo_lang.json"; // in the vault's content.hba
		constexpr std::string_view strings_key = "strings";
		constexpr std::string_view window_title_key = "demo.window_title";

		// "Helbreath SDL Demo <client release and build id>" on every window, the demo's name leading
		void title_windows()
		{
			std::string name;
			try
			{
				const std::optional<std::vector<std::uint8_t>> bytes = hb::demo::vault::read_content(lang_entry);
				if (!bytes)
				{
					return;
				}
				name = nlohmann::json::parse(*bytes).at(std::string(strings_key)).at(std::string(window_title_key)).get<std::string>();
			}
			catch (const std::exception& error)
			{
				hb::log::error("demo: {} unreadable: {}", lang_entry, error.what());
				return;
			}
			const std::string title =
				std::format("{} {}", name, hb::shared::version_string(hb::shared::component::client));
			int count = 0;
			if (SDL_Window** windows = SDL_GetWindows(&count))
			{
				for (int i = 0; i < count; ++i)
				{
					SDL_SetWindowTitle(windows[i], title.c_str());
				}
				SDL_free(windows);
			}
		}
	}

	main_menu_screen::main_menu_screen(screen_context& context)
		: screen(context)
	{
	}

	void main_menu_screen::handle_event(const event& incoming)
	{
		if (notice)
		{
			static_cast<void>(notice->handle_event(incoming));
		}
	}

	void main_menu_screen::update(double step_seconds)
	{
		if (!notice)
		{
			notice = std::make_unique<overlay>(m_context);
		}
		notice->update(step_seconds);
		hb::demo::world_host* host = hb::demo::world_host::current();
		if (world_entered || leaving || host == nullptr)
		{
			entering.reset();
			notice.reset();
			m_context.manager.set_screen<exit_screen>();
			return;
		}
		if (failure_shown)
		{
			return; // the player dismisses it
		}
		const auto fail = [&](std::string_view text_id)
		{
			entering.reset();
			failure_shown = true;
			notice->show_message(lang::get("entergame.title"), lang::get(text_id), []() { leaving = true; });
		};
		if (host->failed())
		{
			fail("entergame.failed_unavailable");
			return;
		}
		if (!entering)
		{
			const std::optional<hb::demo::world_entry> entry = host->entry();
			if (!entry.has_value())
			{
				if (!notice->is_active())
				{
					notice->show_busy(lang::get("entergame.title"), lang::get("world.entering"), {});
				}
				return; // still booting
			}
			title_windows();
			entering = std::make_unique<hb::demo::login_link>(*entry);
		}
		const std::optional<hb::demo::world_ticket> ticket = entering->poll();
		if (const std::optional<hb::shared::net::preload_result> refused = entering->refusal())
		{
			fail(preload_failure_id(*refused));
			return;
		}
		if (!ticket.has_value())
		{
			return;
		}
		entering.reset();
		notice.reset();
		world_entered = true;
		m_context.manager.set_screen<in_game_screen>(ticket->host, ticket->port, ticket->ticket,
		                                             ticket->character_name);
	}

	void main_menu_screen::render(renderer& target)
	{
		target.clear(background_color);
		if (notice)
		{
			notice->render(target);
		}
	}

#ifdef DEF_CLAUDE_TESTING
	std::vector<agent_widget> main_menu_screen::agent_widgets()
	{
		return {};
	}
#endif

	// The login screen shares the menu's dust; kept as the original computes it (src/client/main_menu_screen.cpp).
	particle_config main_menu_screen::backdrop_dust(int out_w, int out_h)
	{
		const float scale = static_cast<float>(out_h) / static_cast<float>(native_height);
		const float area_ratio = static_cast<float>(out_w) * static_cast<float>(out_h)
		                         / (static_cast<float>(native_width) * static_cast<float>(native_height));
		particle_config dust;
		dust.bounds = rect{0, 0, out_w, out_h};
		dust.count = static_cast<int>(dust_count_at_view * area_ratio + round_to_nearest);
		dust.drift_x = dust_drift_x * scale;
		dust.swirl_amplitude = dust_swirl_amplitude * scale;
		dust.swirl_frequency = dust_swirl_frequency / scale;
		dust.size_min = dust_size_min * scale;
		dust.size_max = dust_size_max * scale;
		dust.edge_fade = dust_edge_fade * scale;
		dust.trail_spacing = dust_trail_spacing * scale;
		return dust;
	}

} // namespace hb::client
