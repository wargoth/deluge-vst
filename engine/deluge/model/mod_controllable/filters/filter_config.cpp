#include "filter_config.h"
#include "mem_functions.h"
#include "util/container/enum_to_string_map.hpp"

// converts lpf/hpf mode to string for saving
char const* filterRouteToString(FilterRoute route) {
	constexpr EnumStringMap<FilterRoute, kNumFilterRoutes> routeMap({{
	    {FilterRoute::LOW_TO_HIGH, "L2H"},
	    {FilterRoute::PARALLEL, "PARA"},
	    {FilterRoute::HIGH_TO_LOW, "H2L"},
	}});
	return routeMap(route);
}

FilterRoute stringToFilterRoute(char const* string) {
	constexpr EnumStringMap<FilterRoute, kNumFilterRoutes> routeMap({{
	    {FilterRoute::LOW_TO_HIGH, "L2H"},
	    {FilterRoute::PARALLEL, "PARA"},
	    {FilterRoute::HIGH_TO_LOW, "H2L"},
	}});
	return routeMap(string);
}

FilterMode stringToLPFType(char const* string) {
	constexpr EnumStringMap<FilterMode, kNumFilterModes> filterMap({{{FilterMode::TRANSISTOR_12DB, "12dB"},
	                                                                 {FilterMode::TRANSISTOR_24DB, "24dB"},
	                                                                 {FilterMode::TRANSISTOR_24DB_DRIVE, "24dBDrive"},
	                                                                 {FilterMode::SVF_BAND, "SVF_Band"},
	                                                                 {FilterMode::SVF_NOTCH, "SVF_Notch"},
	                                                                 {FilterMode::HPLADDER, "HPLadder"},
	                                                                 {FilterMode::OFF, "Off"}}});
	return filterMap(string);
}
char const* lpfTypeToString(FilterMode mode) {
	constexpr EnumStringMap<FilterMode, kNumFilterModes> filterMap({{{FilterMode::TRANSISTOR_12DB, "12dB"},
	                                                                 {FilterMode::TRANSISTOR_24DB, "24dB"},
	                                                                 {FilterMode::TRANSISTOR_24DB_DRIVE, "24dBDrive"},
	                                                                 {FilterMode::SVF_BAND, "SVF_Band"},
	                                                                 {FilterMode::SVF_NOTCH, "SVF_Notch"},
	                                                                 {FilterMode::HPLADDER, "HPLadder"},
	                                                                 {FilterMode::OFF, "Off"}}});
	return filterMap(mode);
}
