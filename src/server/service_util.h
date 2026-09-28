#pragma once

#include <algorithm>

namespace hb::server
{

	// Sort each bucket's vector ascending by a member field. The db access layer has no ORDER BY, so
	// services that group loaded rows into per-key buckets impose their display order here after load.
	template <class bucket_map, class element_type, class field_type>
	void sort_buckets_by_order(bucket_map& buckets, field_type element_type::*field)
	{
		for (auto& [key, entries] : buckets)
		{
			std::sort(entries.begin(), entries.end(),
			          [field](const element_type& a, const element_type& b) { return a.*field < b.*field; });
		}
	}

} // namespace hb::server
