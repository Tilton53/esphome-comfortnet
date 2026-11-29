#pragma once

#include "esphome/components/climate/climate.h"

namespace furnace_site {

// The PID hook and supervisor choose actions independently; publish inline
// from the caller so their automation order does not change.
inline void publish_action_if_changed(esphome::climate::Climate &climate, esphome::climate::ClimateAction action) {
  if (climate.action != action) {
    climate.action = action;
    climate.publish_state();
  }
}

}  // namespace furnace_site
