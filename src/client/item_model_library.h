#pragma once

#include "model_sex.h"
#include "player_model.h"
#include "renderer.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace hb::client
{

	class asset_archives;

	// models.hba: the item meshes' metadata (the exporter writes it beside models/items/<key>_<sex>.glb).
	inline constexpr std::string_view item_models_entry = "data/item_models.json";
	// the item glb of a key and sex when the metadata names none
	inline constexpr std::string_view item_model_entry_prefix = "models/items/";
	inline constexpr std::string_view item_model_entry_suffix = ".glb";

	// How an item's mesh behaves on the body (item_models.json "kind").
	enum class item_kind : std::uint8_t
	{
		rigid,
		soft,
		hybrid,
		cloth,
	};

	// The fingers a hand curls (item_models.json "curl": five per hand).
	inline constexpr std::size_t item_finger_count = 5;

	// One item look in data/item_models.json.
	struct item_model_info
	{
		std::string key;                          // "long_sword"; the glb is <key>_<sex>
		std::vector<std::uint32_t> display_ids;   // every display id drawn with this mesh
		std::string slot;
		std::string rank;                         // a key of the bands
		item_kind kind = item_kind::rigid;
		std::array<std::string, model_sex_count> glb; // glb entries by sex
		std::int32_t rank_order = 0;              // rank as a number: a higher one draws over and hides a lower one
		// zones fully covered, one bit per zone id, by sex then by cover group (cover_groups: sets of clips). A list in
		// the file serves every group (and both sexes without a sex object); a group an object leaves out covers none.
		// Each vector holds one mask per group (one when the file has no cover_groups).
		std::array<std::vector<std::uint32_t>, model_sex_count> covers;
		std::array<std::vector<std::uint32_t>, model_sex_count> covers_doll; // the same on the character sheet doll

		// What a body hides while its clip is in group `lead` and (mid-crossfade) the outgoing clip in `other`: only
		// what both groups cover, so nothing pops through as the pose changes. A group past the list covers none.
		[[nodiscard]] std::uint32_t covers_in(model_sex sex, std::uint8_t lead, std::uint8_t other, bool doll) const
		{
			const std::vector<std::uint32_t>& masks = (doll ? covers_doll : covers)[static_cast<std::size_t>(sex)];
			const auto mask_of = [&masks](std::uint8_t group) { return group < masks.size() ? masks[group] : 0U; };
			return mask_of(lead) & mask_of(other);
		}
		// underwear this item hides while worn as a mesh, by sex: the pieces it lists, and whether the body's one
		// underwear region is hidden (hides_underwear_mask non-zero: the region takes the skin colour)
		std::array<std::vector<std::string>, model_sex_count> hides_underwear;
		std::array<std::uint32_t, model_sex_count> hides_underwear_mask{};
		std::string hold;                         // a hold class, empty = not held
		std::array<float, item_finger_count> curl_right{};
		std::array<float, item_finger_count> curl_left{};
		std::vector<std::string> tint_materials;  // materials the item's colour tints
		std::uint32_t tris = 0;
	};

	// What the renderer needs of one item look for one sex, once it is loaded and uploaded.
	struct item_view
	{
		const item_model_info* info = nullptr;
		const player_model* model = nullptr;
		model_mesh_id mesh = no_model_mesh;  // none = not drawable (no mesh, not on the body, or the upload failed)
		std::uint32_t tail_joints = 0;       // joints past the body's
		std::uint32_t submesh_mask = 0;      // every submesh the mesh holds (at most max_model_submeshes)
		std::uint32_t tint_mask = 0;         // the submeshes whose material is in tint_materials
		// per submesh: the mean luminance (0..1) of its texture's visible texels, for the luminance tint's exponent
		std::span<const float> mean_luma;
	};

	// One entry of item_models.json "cover_groups": a name and the clips it holds; the group written "*" takes every
	// clip no other group names.
	inline constexpr std::string_view cover_group_rest = "*";
	struct cover_group
	{
		std::string name;
		std::vector<std::string> clips;
		bool rest = false;
	};

	// The standoff range of one rank, mm off the skin.
	struct item_band
	{
		std::string rank;
		float min_mm = 0.0f;
		float max_mm = 0.0f;
	};

	// The 3D item meshes: data/item_models.json parsed at load, each <key>_<sex>.glb read on its first request and
	// checked against that sex's body (the body's joints first, in order, with the same inverse binds; joints past
	// them are tail joints, counted). Results are cached, a failure included, so a bad key is not retried per frame.
	// NOT thread safe; borrows the archive set (it outlives the library) and the bodies given to load().
	class item_model_library
	{
	public:
		// Parses item_models.json. A missing file is an empty library (one info line); a malformed row is logged and
		// skipped. bodies are the skeletons the items must fit (nullptr = that sex has no body, so no item loads).
		void load(const asset_archives& archives, const std::array<const player_model*, model_sex_count>& bodies);

		[[nodiscard]] bool empty() const
		{
			return m_items.empty();
		}

		// The mesh for a display id and sex, loaded on first use; nullptr when the id has no mesh or the glb is absent,
		// malformed or not on the body's skeleton.
		[[nodiscard]] const player_model* find(std::uint32_t display_id, model_sex sex);
		// The same by key (the self-test, tools).
		[[nodiscard]] const player_model* find_key(std::string_view key, model_sex sex);

		// The renderer the item meshes upload to (on their first request); without one no item has a mesh.
		void attach(renderer& target)
		{
			m_renderer = &target;
		}
		// A display id's item for a sex, loaded, checked to fit the body's palette (its joints are the body's plus its
		// tail) and uploaded on first use, cached either way; nullptr when the id has no drawable mesh (none, refused,
		// does not fit, or the upload failed: logged once), so its piece stays a sprite. The pointer is stable until
		// the next load().
		[[nodiscard]] const item_view* view(std::uint32_t display_id, model_sex sex);

		// The metadata of a display id / key, or nullptr.
		[[nodiscard]] const item_model_info* info(std::uint32_t display_id) const;
		[[nodiscard]] const item_model_info* info_key(std::string_view key) const;
		// Joints a loaded item holds past the body's (0 when not loaded).
		[[nodiscard]] std::size_t tail_joints(std::string_view key, model_sex sex) const;

		// zone id -> name (index 0 = "none"); at most max_cover_zone + 1
		[[nodiscard]] std::span<const std::string> zone_names() const
		{
			return m_zones;
		}
		[[nodiscard]] std::span<const item_band> bands() const
		{
			return m_bands;
		}
		// The cover groups in the file (empty = one implicit group of every clip), and the group a body's clip falls in
		// (a table built at load: the "*" group takes every clip no group names; the bind pose, an empty name, too).
		[[nodiscard]] std::span<const cover_group> cover_groups() const
		{
			return m_cover_groups;
		}
		[[nodiscard]] std::uint8_t cover_group_of(model_sex sex, std::string_view clip) const;
		[[nodiscard]] std::span<const std::string> hold_classes() const
		{
			return m_hold_classes;
		}
		[[nodiscard]] std::span<const std::string> rank_order() const
		{
			return m_rank_order;
		}
		[[nodiscard]] std::span<const std::string> fingers() const
		{
			return m_fingers;
		}
		// every parsed item, in file order
		[[nodiscard]] std::size_t item_count() const
		{
			return m_items.size();
		}
		[[nodiscard]] const item_model_info& item_at(std::size_t index) const
		{
			return m_items[index].info;
		}

	private:
		enum class load_state : std::uint8_t
		{
			not_tried,
			loaded,
			failed,
		};
		struct sex_model
		{
			load_state state = load_state::not_tried;
			std::unique_ptr<player_model> model;
			std::size_t tail_joints = 0;
			item_view view; // filled once the mesh is uploaded (view.mesh none until then)
			bool upload_tried = false;
			std::uint32_t submesh_mask = 0;
			std::uint32_t tint_mask = 0;
			std::vector<float> mean_luma; // by submesh: the texture's mean luminance (1 = untextured)
		};
		struct item_entry
		{
			item_model_info info;
			std::array<sex_model, model_sex_count> models;
		};

		[[nodiscard]] const player_model* load_model(item_entry& entry, model_sex sex);
		[[nodiscard]] item_entry* find_entry(std::string_view key);

		const asset_archives* m_archives = nullptr;
		renderer* m_renderer = nullptr;
		std::array<const player_model*, model_sex_count> m_bodies{};
		std::vector<std::string> m_zones;
		std::vector<item_band> m_bands;
		// info.hides_underwear_mask from its names (any listed piece hides the body's underwear region)
		void resolve_underwear(item_model_info& info) const;
		// m_rest_group and m_clip_groups from m_cover_groups and the bodies' clips
		void build_clip_groups();
		std::vector<cover_group> m_cover_groups;
		std::vector<std::string> m_group_names; // m_cover_groups' names, the keys a covers object is read by
		// per sex: each body clip's name and group (cover_group_of)
		std::array<std::vector<std::pair<std::string, std::uint8_t>>, model_sex_count> m_clip_groups;
		std::uint8_t m_rest_group = 0;
		std::vector<std::string> m_hold_classes; // the "name" of each hold_classes row
		std::vector<std::string> m_rank_order;   // "rank_order": the ranks, lowest layer first (the numeric order)
		std::vector<std::string> m_fingers;      // "fingers": the curl order, thumb..pinky
		std::vector<item_entry> m_items;
		std::unordered_map<std::uint32_t, std::size_t> m_by_display; // display id -> m_items index (first row wins)
	};

} // namespace hb::client
