"""Make the Home Assistant furnace lambda helpers available to ESPHome."""

import esphome.config_validation as cv

DEPENDENCIES = ["climate"]
CONFIG_SCHEMA = cv.Schema({})
