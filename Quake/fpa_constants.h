/**
 * \file fpa_constants.h
 * \brief Native Angband game constants
 *
 * Copyright (c) 2000 Robert Ruehlmann
 *
 * This software may be copied and distributed for educational, research,
 * and not for profit purposes provided that this copyright and statement
 * are included in all such copies.
 */

/* Angband init.h, limited to fields populated by constants.txt. */
#ifndef FPA_CONSTANTS_H
#define FPA_CONSTANTS_H
#include <stdint.h>

/* Define a level of severity for a non-O critical */
struct critical_level {
	struct critical_level *next;
	int cutoff;		/* powers less than this are included;
					ignored for last level */
	int mult;		/* damage multiplier for this level */
	int add;		/* additive damage for this level */
	int msgt;		/* message type to use for this level */
};

/* Define a level of severity for an O critical */
struct o_critical_level {
	struct o_critical_level *next;
	unsigned int chance;		/* one in chance of this level unless
						this is the last level; the rest
						go to the next level */
	unsigned int added_dice;	/* number of dice added for this
						level */
	int msgt;			/* message type to use for this level */
};

struct angband_constants
{
	/* Maxima of things on a given level, read from constants.txt */
	uint16_t level_monster_max;	/**< Maximum number of monsters on a given level */

	/* Monster generation constants, read from constants.txt */
	uint16_t alloc_monster_chance;	/**< 1/per-turn-chance of generation */
	uint16_t level_monster_min;	/**< Minimum number generated */
	uint16_t town_monsters_day;	/**< Townsfolk generated - day */
	uint16_t town_monsters_night;	/**< Townsfolk generated  - night */
	uint16_t repro_monster_max;	/**< Maximum breeders on a level */
	uint16_t ood_monster_chance;	/**< Chance of OoD monster is 1 in this */
	uint16_t ood_monster_amount;	/**< Max number of levels OoD */
	uint16_t monster_group_max;	/**< Maximum size of a group */
	uint16_t monster_group_dist;	/**< Max dist of a group from a related group */

	/* Monster gameplay constants, read from constants.txt */
	uint16_t glyph_hardness;	/**< How hard for a monster to break a glyph */
	uint16_t repro_monster_rate;	/**< Monster reproduction rate-slower */
	uint16_t life_drain_percent;	/**< Percent of player life drained */
	uint16_t flee_range;		/**< Monsters run this many grids out of view */
	uint16_t turn_range;		/**< Monsters turn to fight closer than this */

	/* Dungeon generation constants, read from constants.txt */
	uint16_t level_room_max;	/**< Maximum number of rooms on a level */
	uint16_t level_door_max;	/**< Maximum number of potential doors on a level */
	uint16_t wall_pierce_max;	/**< Maximum number of potential wall piercings */
	uint16_t tunn_grid_max;		/**< Maximum number of tunnel grids */
	uint16_t room_item_av;		/**< Average number of items in rooms */
	uint16_t both_item_av;		/**< Average number of items in random places */
	uint16_t both_gold_av;		/**< Average number of money items */
	uint16_t level_pit_max;		/**< Maximum number of pits on a level */

	/* World shape constants, read from constants.txt */
	uint16_t max_depth;	/* Maximum dungeon level */
	uint16_t day_length;	/* Number of turns from dawn to dawn */
	uint16_t dungeon_hgt;	/**< Maximum number of vertical grids on a level */
	uint16_t dungeon_wid;	/**< Maximum number of horizontical grids on a level */
	uint16_t town_hgt;	/**< Maximum number of vertical grids in the town */
	uint16_t town_wid;	/**< Maximum number of horizontical grids in the town */
	uint16_t feeling_total;	/* Total number of feeling squares per level */
	uint16_t feeling_need;	/* Squares needed to see to get first feeling */
	uint16_t stair_skip;	/* Number of levels to skip for each down stair */
	uint16_t move_energy;	/* Energy the player or monster needs to move */

	/* Carrying capacity constants, read from constants.txt */
	uint16_t pack_size;		/**< Maximum number of pack slots */
	uint16_t quiver_size;		/**< Maximum number of quiver slots */
	uint16_t quiver_slot_size;	/**< Maximum number of missiles per quiver slot */
	uint16_t thrown_quiver_mult;	/**< Size multiplier for non-ammo in quiver */
	uint16_t floor_size;		/**< Maximum number of items per floor grid */

	/* Store parameters, read from constants.txt */
	uint16_t store_inven_max;	/**< Maximum number of objects in store inventory */
	uint16_t store_turns;		/**< Number of turns between turnovers */
	uint16_t store_shuffle;		/**< 1/per-day-chance of owner changing */
	uint16_t store_magic_level;	/**< Level for apply_magic() in normal stores */

	/* Object creation constants, read from constants.txt */
	uint16_t max_obj_depth;	/* Maximum depth used in object allocation */
	uint16_t great_obj;	/* 1/chance of inflating the requested object level */
	uint16_t great_ego;	/* 1/chance of inflating the requested ego item level */
	uint16_t fuel_torch;	/* Maximum amount of fuel in a torch */
	uint16_t fuel_lamp;	/* Maximum amount of fuel in a lantern */
	uint16_t default_lamp;	/* Default amount of fuel in a lantern  */

	/* Player constants, read from constants.txt */
	uint16_t max_sight;	/* Maximum visual range */
	uint16_t max_range;	/* Maximum missile and spell range */
	uint16_t start_gold;	/* Amount of gold the player starts with */
	uint16_t food_value;	/* Number of turns 1% of food lasts */

	/*
	 * Constants for non-O melee critical calculations; read from
	 * constants.txt
	 */
	int m_crit_debuff_toh;
	int m_crit_chance_weight_scl;
	int m_crit_chance_toh_scl;
	int m_crit_chance_level_scl;
	int m_crit_chance_toh_skill_scl;
	int m_crit_chance_offset;
	int m_crit_chance_range;
	int m_crit_power_weight_scl;
	int m_crit_power_random;
	struct critical_level *m_crit_level_head;

	/*
	 * Constants for non-O ranged critical calculations; read from
	 * constants.txt
	 */
	int r_crit_debuff_toh;
	int r_crit_chance_weight_scl;
	int r_crit_chance_toh_scl;
	int r_crit_chance_level_scl;
	int r_crit_chance_launched_toh_skill_scl;
	int r_crit_chance_thrown_toh_skill_scl;
	int r_crit_chance_offset;
	int r_crit_chance_range;
	int r_crit_power_weight_scl;
	int r_crit_power_random;
	struct critical_level *r_crit_level_head;

	/*
	 * Constants for O melee critical calculations; read from
	 * constants.txt
	 */
	int o_m_crit_debuff_toh;
	int o_m_crit_power_toh_scl_num;
	int o_m_crit_power_toh_scl_den;
	int o_m_crit_chance_power_scl_num;
	int o_m_crit_chance_power_scl_den;
	int o_m_crit_chance_add_den;
	struct o_critical_level *o_m_crit_level_head;

	/*
	 * Constants for O ranged critical calculations; read from
	 * constants.txt
	 */
	int o_r_crit_debuff_toh;
	int o_r_crit_power_launched_toh_scl_num;
	int o_r_crit_power_launched_toh_scl_den;
	int o_r_crit_power_thrown_toh_scl_num;
	int o_r_crit_power_thrown_toh_scl_den;
	int o_r_crit_chance_power_scl_num;
	int o_r_crit_chance_power_scl_den;
	int o_r_crit_chance_add_den;
	struct o_critical_level *o_r_crit_level_head;
};

/* Destructively parse a writable buffer. Zero on success, failing line otherwise.
 * The returned data belongs to the application and survives map changes. */
int FPA_ConstantsInit (char *text);
const struct angband_constants *FPA_Constants (void);
void FPA_ConstantsShutdown (void);
#endif
