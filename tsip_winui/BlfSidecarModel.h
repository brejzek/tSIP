#pragma once

#include "BlfConfigHelper.h"

#include <algorithm>
#include <cstdint>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace tsip_winui_cfg {

enum class BlfGroup {
	People = 0,
	Parking = 1
};

enum class BlfClickAction {
	Default = 0,
	DialOnly = 1,
	BlindTransfer = 2,
	AttendedTransfer = 3
};

enum class BlfDensity {
	Compact = 0,
	Standard = 1,
	Large = 2
};

enum class SidecarKeyType {
	Blf = 0,
	SpeedDial = 1
};

inline std::string SidecarKeyTypeToString(SidecarKeyType t) {
	return (t == SidecarKeyType::SpeedDial) ? "speed_dial" : "blf";
}

inline bool ParseSidecarKeyType(const std::string &s, SidecarKeyType &out) {
	const std::string low = ToLowerAscii(TrimAscii(s));
	if (low == "blf") {
		out = SidecarKeyType::Blf;
		return true;
	}
	if (low == "speed_dial" || low == "speeddial" || low == "speed-dial") {
		out = SidecarKeyType::SpeedDial;
		return true;
	}
	return false;
}

inline bool IsValidSpeedDialTarget(const std::string &raw) {
	const std::string t = TrimAscii(raw);
	if (t.empty() || t.size() > 128)
		return false;
	for (unsigned char ch : t) {
		if (ch < 0x21 || ch > 0x7E)
			return false;
	}
	return true;
}

inline int SidecarRowHeightPx(BlfDensity d) {
	switch (d) {
	case BlfDensity::Compact: return 44;
	case BlfDensity::Large: return 76;
	case BlfDensity::Standard:
	default: return 60;
	}
}

inline std::string DensityToString(BlfDensity d) {
	switch (d) {
	case BlfDensity::Compact: return "compact";
	case BlfDensity::Large: return "large";
	case BlfDensity::Standard:
	default: return "standard";
	}
}

inline bool ParseDensityString(const std::string &s, BlfDensity &out) {
	const std::string low = ToLowerAscii(TrimAscii(s));
	if (low == "compact") {
		out = BlfDensity::Compact;
		return true;
	}
	if (low == "standard") {
		out = BlfDensity::Standard;
		return true;
	}
	if (low == "large") {
		out = BlfDensity::Large;
		return true;
	}
	return false;
}

struct BlfSidecarKey {
	std::string id;
	std::string extension;
	std::string display_name;
	BlfGroup group{BlfGroup::People};
	int row{0};
	int col{0}; // 0 = People, 1 = Parking
	BlfClickAction click_action{BlfClickAction::Default};
	SidecarKeyType key_type{SidecarKeyType::Blf};
	std::string description;
};

struct BlfSidecarLayout {
	static constexpr int kMinRows = 1;
	static constexpr int kMaxRows = 50;
	static constexpr int kDefaultRows = 5;

	int schema_version{4};
	int row_count{kDefaultRows};
	BlfDensity density{BlfDensity::Standard};
	std::string people_heading{"PEOPLE"};
	std::string parking_heading{"PARKING"};
	bool locked{true};
	uint64_t next_id_seq{1};
	std::vector<BlfSidecarKey> keys;
};

struct SidecarRepairReport {
	int dropped_invalid{0};
	int relocated_conflicts{0};
	int clamped_rows{0};
};

inline int GroupToCol(BlfGroup g) {
	return (g == BlfGroup::Parking) ? 1 : 0;
}

inline BlfGroup ColToGroup(int col) {
	return (col == 1) ? BlfGroup::Parking : BlfGroup::People;
}

inline std::string AllocateKeyId(BlfSidecarLayout &layout) {
	for (;;) {
		std::string candidate = "key_" + std::to_string(layout.next_id_seq++);
		bool exists = false;
		for (const auto &k : layout.keys) {
			if (k.id == candidate) {
				exists = true;
				break;
			}
		}
		if (!exists)
			return candidate;
	}
}

inline BlfSidecarKey *FindKeyAt(BlfSidecarLayout &layout, int row, int col) {
	for (auto &k : layout.keys) {
		if (k.row == row && k.col == col)
			return &k;
	}
	return nullptr;
}

inline const BlfSidecarKey *FindKeyAt(const BlfSidecarLayout &layout, int row, int col) {
	for (const auto &k : layout.keys) {
		if (k.row == row && k.col == col)
			return &k;
	}
	return nullptr;
}

inline BlfSidecarKey *FindKeyById(BlfSidecarLayout &layout, const std::string &id) {
	if (id.empty())
		return nullptr;
	for (auto &k : layout.keys) {
		if (k.id == id)
			return &k;
	}
	return nullptr;
}

inline const BlfSidecarKey *FindKeyById(const BlfSidecarLayout &layout, const std::string &id) {
	if (id.empty())
		return nullptr;
	for (const auto &k : layout.keys) {
		if (k.id == id)
			return &k;
	}
	return nullptr;
}

inline bool IsValidSlot(const BlfSidecarLayout &layout, int row, int col) {
	return row >= 0 && row < layout.row_count && (col == 0 || col == 1);
}

inline bool MoveOrSwapKey(BlfSidecarLayout &layout, int src_row, int src_col, int dst_row, int dst_col) {
	if (!IsValidSlot(layout, src_row, src_col) || !IsValidSlot(layout, dst_row, dst_col))
		return false;
	if (src_row == dst_row && src_col == dst_col)
		return false;

	BlfSidecarKey *src = FindKeyAt(layout, src_row, src_col);
	if (!src)
		return false;

	BlfSidecarKey *dst = FindKeyAt(layout, dst_row, dst_col);
	if (!dst) {
		src->row = dst_row;
		src->col = dst_col;
		src->group = ColToGroup(dst_col);
		return true;
	}

	std::swap(src->row, dst->row);
	std::swap(src->col, dst->col);
	src->group = ColToGroup(src->col);
	dst->group = ColToGroup(dst->col);
	return true;
}

inline bool SetKeyAt(BlfSidecarLayout &layout,
                     int row,
                     int col,
                     const std::string &raw_ext,
                     const std::string &raw_name,
                     BlfClickAction action,
                     std::string &out_error,
                     SidecarKeyType key_type = SidecarKeyType::Blf,
                     const std::string &raw_description = "") {
	if (!IsValidSlot(layout, row, col)) {
		out_error = "Invalid sidecar slot position.";
		return false;
	}

	const std::string ext = TrimAscii(raw_ext);
	if (key_type == SidecarKeyType::SpeedDial) {
		if (!IsValidSpeedDialTarget(ext)) {
			out_error = ext.empty()
			                ? "Number or SIP URI cannot be empty."
			                : ("Invalid Speed Dial target: '" + ext + "'.");
			return false;
		}
	} else {
		if (!IsValidBlfExtension(ext)) {
			out_error = ext.empty()
			                ? "Extension cannot be empty."
			                : ("Invalid BLF extension: '" + ext + "'.");
			return false;
		}
	}

	std::string name = TrimAscii(raw_name);
	if (name.empty()) {
		name = (key_type == SidecarKeyType::SpeedDial) ? ext : ("Ext " + ext);
	}
	const std::string desc = TrimAscii(raw_description);

	if (BlfSidecarKey *existing = FindKeyAt(layout, row, col)) {
		existing->extension = ext;
		existing->display_name = name;
		existing->description = desc;
		existing->key_type = key_type;
		existing->col = col;
		existing->group = ColToGroup(col);
		existing->click_action = (key_type == SidecarKeyType::SpeedDial) ? BlfClickAction::DialOnly : action;
		if (existing->id.empty()) {
			existing->id = AllocateKeyId(layout);
		}
		return true;
	}

	BlfSidecarKey key;
	key.id = AllocateKeyId(layout);
	key.extension = ext;
	key.display_name = name;
	key.description = desc;
	key.key_type = key_type;
	key.row = row;
	key.col = col;
	key.group = ColToGroup(col);
	key.click_action = (key_type == SidecarKeyType::SpeedDial) ? BlfClickAction::DialOnly : action;
	layout.keys.push_back(std::move(key));
	return true;
}

inline bool RemoveKeyAt(BlfSidecarLayout &layout, int row, int col) {
	for (auto it = layout.keys.begin(); it != layout.keys.end(); ++it) {
		if (it->row == row && it->col == col) {
			layout.keys.erase(it);
			return true;
		}
	}
	return false;
}

inline bool AddRow(BlfSidecarLayout &layout) {
	if (layout.row_count >= BlfSidecarLayout::kMaxRows)
		return false;
	++layout.row_count;
	return true;
}

inline bool RemoveLastRow(BlfSidecarLayout &layout, std::string &out_error) {
	if (layout.row_count <= BlfSidecarLayout::kMinRows) {
		out_error = "Sidecar must have at least 1 row.";
		return false;
	}
	const int last_row = layout.row_count - 1;
	for (const auto &k : layout.keys) {
		if (k.row == last_row) {
			out_error = "Cannot remove row " + std::to_string(last_row + 1) + " while it still contains a key.";
			return false;
		}
	}
	--layout.row_count;
	return true;
}

inline void SetColumnHeadings(BlfSidecarLayout &layout, const std::string &people, const std::string &parking) {
	const std::string p = TrimAscii(people);
	const std::string k = TrimAscii(parking);
	layout.people_heading = p.empty() ? "PEOPLE" : p;
	layout.parking_heading = k.empty() ? "PARKING" : k;
}

inline int FindFirstFreeRowInCol(const BlfSidecarLayout &layout, int col) {
	for (int r = 0; r < layout.row_count; ++r) {
		if (!FindKeyAt(layout, r, col))
			return r;
	}
	return -1;
}

inline bool FindFirstFreeSlot(const BlfSidecarLayout &layout, int preferred_col, int &out_row, int &out_col) {
	const int r1 = FindFirstFreeRowInCol(layout, preferred_col);
	if (r1 >= 0) {
		out_row = r1;
		out_col = preferred_col;
		return true;
	}
	const int other_col = (preferred_col == 0) ? 1 : 0;
	const int r2 = FindFirstFreeRowInCol(layout, other_col);
	if (r2 >= 0) {
		out_row = r2;
		out_col = other_col;
		return true;
	}
	return false;
}

inline SidecarRepairReport ValidateAndRepairLayout(BlfSidecarLayout &layout) {
	SidecarRepairReport report;
	layout.schema_version = 4;

	if (layout.row_count < BlfSidecarLayout::kMinRows) {
		layout.row_count = BlfSidecarLayout::kMinRows;
		++report.clamped_rows;
	} else if (layout.row_count > BlfSidecarLayout::kMaxRows) {
		layout.row_count = BlfSidecarLayout::kMaxRows;
		++report.clamped_rows;
	}

	SetColumnHeadings(layout, layout.people_heading, layout.parking_heading);

	std::vector<BlfSidecarKey> valid_keys;
	valid_keys.reserve(layout.keys.size());
	std::set<std::string> used_ids;

	for (auto k : layout.keys) {
		k.extension = TrimAscii(k.extension);
		k.display_name = TrimAscii(k.display_name);
		k.description = TrimAscii(k.description);
		const bool ok = (k.key_type == SidecarKeyType::SpeedDial)
		                    ? IsValidSpeedDialTarget(k.extension)
		                    : IsValidBlfExtension(k.extension);
		if (!ok) {
			++report.dropped_invalid;
			continue;
		}
		if (k.display_name.empty()) {
			k.display_name = (k.key_type == SidecarKeyType::SpeedDial) ? k.extension : ("Ext " + k.extension);
		}
		k.col = (k.col == 1) ? 1 : 0;
		k.group = ColToGroup(k.col);
		if (k.id.empty() || !used_ids.insert(k.id).second) {
			k.id = AllocateKeyId(layout);
			used_ids.insert(k.id);
		}
		if (k.row < 0) {
			k.row = 0;
			++report.clamped_rows;
		} else if (k.row >= layout.row_count) {
			if (k.row < BlfSidecarLayout::kMaxRows) {
				layout.row_count = k.row + 1;
				++report.clamped_rows;
			} else {
				k.row = BlfSidecarLayout::kMaxRows - 1;
				layout.row_count = BlfSidecarLayout::kMaxRows;
				++report.clamped_rows;
			}
		}
		valid_keys.push_back(std::move(k));
	}

	layout.keys.clear();
	std::set<std::pair<int, int>> occupied;
	std::vector<BlfSidecarKey> pending_relocate;

	for (auto &k : valid_keys) {
		if (occupied.insert({k.row, k.col}).second) {
			layout.keys.push_back(std::move(k));
		} else {
			pending_relocate.push_back(std::move(k));
		}
	}

	for (auto &k : pending_relocate) {
		int target_row = -1;
		int target_col = k.col;
		if (!FindFirstFreeSlot(layout, k.col, target_row, target_col)) {
			if (layout.row_count < BlfSidecarLayout::kMaxRows) {
				target_row = layout.row_count;
				target_col = k.col;
				++layout.row_count;
			} else {
				++report.dropped_invalid;
				continue;
			}
		}
		k.row = target_row;
		k.col = target_col;
		k.group = ColToGroup(target_col);
		occupied.insert({k.row, k.col});
		layout.keys.push_back(std::move(k));
		++report.relocated_conflicts;
	}

	return report;
}

inline BlfSidecarLayout CreateDefaultSidecarLayout() {
	BlfSidecarLayout layout;
	layout.row_count = BlfSidecarLayout::kDefaultRows;
	layout.people_heading = "PEOPLE";
	layout.parking_heading = "PARKING";
	layout.locked = true;

	std::string err;
	SetKeyAt(layout, 0, 0, "101", "Front Desk", BlfClickAction::Default, err);
	SetKeyAt(layout, 1, 0, "102", "Support", BlfClickAction::Default, err);
	SetKeyAt(layout, 0, 1, "701", "Park 1", BlfClickAction::Default, err);
	SetKeyAt(layout, 1, 1, "702", "Park 2", BlfClickAction::Default, err);
	return layout;
}

inline BlfSidecarLayout MigrateLegacyBlfs(const std::vector<BlfDraftItem> &legacy_items) {
	BlfSidecarLayout layout;
	layout.people_heading = "PEOPLE";
	layout.parking_heading = "PARKING";
	layout.locked = true;

	int row = 0;
	for (const auto &item : legacy_items) {
		const std::string ext = TrimAscii(item.extension);
		if (!IsValidBlfExtension(ext))
			continue;
		if (row >= BlfSidecarLayout::kMaxRows)
			break;
		if (row >= layout.row_count) {
			layout.row_count = row + 1;
		}
		std::string err;
		SetKeyAt(layout, row, 0, ext, item.name, BlfClickAction::Default, err);
		++row;
	}
	if (layout.row_count < BlfSidecarLayout::kDefaultRows) {
		layout.row_count = BlfSidecarLayout::kDefaultRows;
	}
	return layout;
}

inline std::vector<std::pair<std::string, std::string>> BuildUniqueSubscriptionEntries(const BlfSidecarLayout &layout) {
	std::vector<const BlfSidecarKey *> ordered;
	ordered.reserve(layout.keys.size());
	for (const auto &k : layout.keys) {
		if (k.key_type == SidecarKeyType::Blf) {
			ordered.push_back(&k);
		}
	}
	std::sort(ordered.begin(), ordered.end(), [](const BlfSidecarKey *a, const BlfSidecarKey *b) {
		if (a->col != b->col)
			return a->col < b->col;
		if (a->row != b->row)
			return a->row < b->row;
		return a->id < b->id;
	});

	std::vector<std::pair<std::string, std::string>> result;
	std::set<std::string> seen;
	for (const BlfSidecarKey *k : ordered) {
		const std::string norm = ToLowerAscii(TrimAscii(k->extension));
		if (norm.empty() || !seen.insert(norm).second)
			continue;
		result.emplace_back(k->extension, k->display_name);
	}
	return result;
}

inline std::vector<std::string> BuildUniqueSubscriptions(const BlfSidecarLayout &layout) {
	auto entries = BuildUniqueSubscriptionEntries(layout);
	std::vector<std::string> exts;
	exts.reserve(entries.size());
	for (auto &e : entries) {
		exts.push_back(std::move(e.first));
	}
	return exts;
}

inline bool SubscriptionSetChanged(const BlfSidecarLayout &a, const BlfSidecarLayout &b) {
	std::set<std::string> sa;
	for (const auto &k : a.keys) {
		if (k.key_type != SidecarKeyType::Blf)
			continue;
		std::string norm = ToLowerAscii(TrimAscii(k.extension));
		if (!norm.empty())
			sa.insert(std::move(norm));
	}
	std::set<std::string> sb;
	for (const auto &k : b.keys) {
		if (k.key_type != SidecarKeyType::Blf)
			continue;
		std::string norm = ToLowerAscii(TrimAscii(k.extension));
		if (!norm.empty())
			sb.insert(std::move(norm));
	}
	return sa != sb;
}

inline std::vector<std::string> FindKeyIdsForExtension(const BlfSidecarLayout &layout, const std::string &ext) {
	const std::string norm = ToLowerAscii(TrimAscii(ext));
	std::vector<std::string> ids;
	if (norm.empty())
		return ids;
	for (const auto &k : layout.keys) {
		if (k.key_type == SidecarKeyType::Blf && ToLowerAscii(TrimAscii(k.extension)) == norm) {
			ids.push_back(k.id);
		}
	}
	return ids;
}

} // namespace tsip_winui_cfg
