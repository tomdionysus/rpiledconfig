//
// RPiLEDConfig - app
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the Apache License, Version 2.0 - see LICENSE
//
#include "tracker.h"

#include <algorithm>
#include <cmath>

namespace rpiledconfig::reader {

namespace {

// Kept per tile: two frame periods and a margin at 60 fps, at whatever rate this is.
constexpr double history_frames = 2.4;
constexpr double max_fps = 60;
// A tile read is given up for another only after the LED has been gone from it this long.
constexpr double switch_after_ms = 1000;

}  // namespace

Tracker::Tracker(TrackerConfig config) : _config(config) {}

void Tracker::_resize(int columns, int rows) {
  if (columns == _columns && rows == _rows) return;
  _columns = columns;
  _rows = rows;
  const auto tiles = static_cast<std::size_t>(columns * rows);
  _values.assign(tiles, 0.0);
  _top.assign(tiles, {});
  _detectors.assign(tiles, Detector(DetectorConfig{_config.symbol}));
  _capacity = static_cast<std::size_t>(history_frames * static_cast<double>(frame_symbols) * _config.symbol / 1000 * max_fps);
  _count = 0;
  _head = 0;
  _times.assign(_capacity, 0.0);
  _history.assign(_capacity * tiles, 0.0f);
  _chosen.reset();
  _reader.reset();
  _state = TrackerState{};
}

void Tracker::_measure(const Plane& plane) {
  const int tile = std::max(1, _config.tile);
  const int step = std::max(1, _config.step);
  for (auto& top : _top) top = {0, 0, 0, 0};
  for (int y = 0; y < plane.height; y += step) {
    const std::uint8_t* row = plane.data + static_cast<std::ptrdiff_t>(y) * plane.row_stride;
    auto* tops = &_top[static_cast<std::size_t>((y / tile) * _columns)];
    for (int x = 0; x < plane.width; x += step) {
      const std::uint8_t v = row[static_cast<std::ptrdiff_t>(x) * plane.pixel_stride];
      auto& top = tops[x / tile];
      // The four brightest, smallest first.
      if (v <= top[0]) continue;
      top[0] = v;
      for (int i = 0; i < 3 && top[static_cast<std::size_t>(i)] > top[static_cast<std::size_t>(i + 1)]; ++i)
        std::swap(top[static_cast<std::size_t>(i)], top[static_cast<std::size_t>(i + 1)]);
    }
  }
  for (std::size_t i = 0; i < _top.size(); ++i) _values[i] = (_top[i][0] + _top[i][1] + _top[i][2] + _top[i][3]) / 4.0;
}

const TrackerState& Tracker::push(double t, const Plane& plane) {
  const int tile = std::max(1, _config.tile);
  _resize((plane.width + tile - 1) / tile, (plane.height + tile - 1) / tile);
  _state.plane_width = plane.width;
  _state.plane_height = plane.height;
  _measure(plane);
  _update(t);
  _locate(plane);
  return _state;
}

void Tracker::_locate(const Plane& plane) {
  if (!_state.tile) {
    _state.spot.reset();
    _dark_tile.reset();
    return;
  }

  // The whole picture, not the tile being read: close to the camera in a dim room the LED
  // saturates a patch many tiles wide, any of which reads, and on the A85 the tile taken was at
  // the patch's edge, 240 pixels from the LED.
  const int step = std::max(1, _config.step);
  const int columns = (plane.width + step - 1) / step;
  const int rows = (plane.height + step - 1) / step;
  if (columns <= 0 || rows <= 0) return;
  const auto cells = static_cast<std::size_t>(columns) * static_cast<std::size_t>(rows);

  const auto sample = [&](int column, int row) {
    return plane.data[static_cast<std::ptrdiff_t>(row * step) * plane.row_stride + static_cast<std::ptrdiff_t>(column * step) * plane.pixel_stride];
  };

  if (_dark_tile != _chosen) {
    _state.spot.reset();
    _dark_tile.reset();
  }

  if (!_state.reader.level) {
    _dark.resize(cells);
    for (int row = 0; row < rows; ++row) {
      for (int column = 0; column < columns; ++column) _dark[static_cast<std::size_t>(row * columns + column)] = sample(column, row);
    }
    _dark_tile = _chosen;
    _dark_columns = columns;
    _dark_rows = rows;
    return;
  }

  if (!_dark_tile || _dark_columns != columns || _dark_rows != rows) return;

  // What the LED changed, not what is brightest: a lamp beside it is bright in both.
  _change.resize(cells);
  int largest = 0;
  for (int row = 0; row < rows; ++row) {
    for (int column = 0; column < columns; ++column) {
      const auto at = static_cast<std::size_t>(row * columns + column);
      const int change = sample(column, row) - _dark[at];
      _change[at] = static_cast<std::int16_t>(change);
      largest = std::max(largest, change);
    }
  }
  constexpr int least_change = 16;
  if (largest < least_change) return;

  // Of what changed nearly as much as the most, the largest connected patch: a lens's dimmer
  // reflections of the LED fall below the threshold, and its glow, where the LED saturates the
  // picture, is centred on it.
  const int threshold = largest * 3 / 4;
  _component.assign(cells, 0);
  double weight = 0;
  double sum_x = 0;
  double sum_y = 0;
  std::int32_t label = 0;
  for (std::size_t start = 0; start < cells; ++start) {
    if (_component[start] != 0 || _change[start] < threshold) continue;
    ++label;
    double patch_weight = 0;
    double patch_x = 0;
    double patch_y = 0;
    _queue.clear();
    _queue.push_back(start);
    _component[start] = label;
    for (std::size_t next = 0; next < _queue.size(); ++next) {
      const std::size_t at = _queue[next];
      const int column = static_cast<int>(at % static_cast<std::size_t>(columns));
      const int row = static_cast<int>(at / static_cast<std::size_t>(columns));
      patch_weight += _change[at];
      patch_x += _change[at] * (column * step);
      patch_y += _change[at] * (row * step);
      for (int dy = -1; dy <= 1; ++dy) {
        for (int dx = -1; dx <= 1; ++dx) {
          const int c = column + dx;
          const int r = row + dy;
          if (c < 0 || r < 0 || c >= columns || r >= rows) continue;
          const auto near = static_cast<std::size_t>(r * columns + c);
          if (_component[near] != 0 || _change[near] < threshold) continue;
          _component[near] = label;
          _queue.push_back(near);
        }
      }
    }
    if (patch_weight > weight) {
      weight = patch_weight;
      sum_x = patch_x;
      sum_y = patch_y;
    }
  }
  if (weight <= 0) return;

  // Smoothed, so that the box does not shake with the picture's noise.
  constexpr double follow = 0.3;
  const Spot found{sum_x / weight, sum_y / weight};
  _state.spot = _state.spot ? Spot{_state.spot->x + follow * (found.x - _state.spot->x), _state.spot->y + follow * (found.y - _state.spot->y)} : found;
}

const TrackerState& Tracker::push_values(double t, int columns, int rows, const std::vector<double>& values) {
  _resize(columns, rows);
  _state.plane_width = columns * _config.tile;
  _state.plane_height = rows * _config.tile;
  _values = values;
  return _update(t);
}

const TrackerState& Tracker::_update(double t) {
  const std::size_t tiles = _values.size();
  if (tiles == 0) return _state;

  // History first, so a tile chosen now is given this frame too.
  _times[_head] = t;
  for (std::size_t i = 0; i < tiles; ++i) _history[i * _capacity + _head] = static_cast<float>(_values[i]);
  _head = (_head + 1) % _capacity;
  _count = std::min(_count + 1, _capacity);

  int candidates = 0;
  std::optional<int> best;
  double best_contrast = 0;
  // The strongest few by contrast, for the diagnostics log: an insertion into a short list.
  std::array<std::pair<double, std::size_t>, reported_tiles> strongest{};
  std::size_t strongest_count = 0;
  for (std::size_t i = 0; i < tiles; ++i) {
    const bool seen = _detectors[i].push(t, _values[i]);
    const double contrast = _detectors[i].contrast();
    if (contrast > 0 && (strongest_count < reported_tiles || contrast > strongest[reported_tiles - 1].first)) {
      std::size_t at = std::min(strongest_count, reported_tiles - 1);
      while (at > 0 && strongest[at - 1].first < contrast) {
        strongest[at] = strongest[at - 1];
        --at;
      }
      strongest[at] = {contrast, i};
      strongest_count = std::min(strongest_count + 1, reported_tiles);
    }
    if (!seen) continue;
    ++candidates;
    if (_detectors[i].contrast() > best_contrast) {
      best_contrast = _detectors[i].contrast();
      best = static_cast<int>(i);
    }
  }
  _state.candidates = candidates;
  _state.strongest_count = strongest_count;
  for (std::size_t k = 0; k < strongest_count; ++k) {
    const std::size_t i = strongest[k].second;
    const auto& detector = _detectors[i];
    const int column = static_cast<int>(i) % _columns;
    const int row = static_cast<int>(i) / _columns;
    _state.strongest[k] = TileReport{column * _config.tile, row * _config.tile, detector.middle() - detector.contrast() / 2,
                                     detector.middle() + detector.contrast() / 2, detector.seen()};
  }

  // Keep reading the chosen tile while the LED is there, or briefly gone; otherwise take the
  // best tile the LED is seen in now.
  if (_chosen) {
    const bool there = _detectors[static_cast<std::size_t>(*_chosen)].seen();
    if (there) {
      _chosen_lost_since = -1;
    } else if (_chosen_lost_since < 0) {
      _chosen_lost_since = t;
    }
    if (!there && best && *best != *_chosen && t - _chosen_lost_since >= switch_after_ms) {
      _chosen.reset();
      _reader.reset();
    }
  }
  if (!_chosen && best) {
    _chosen = best;
    _chosen_lost_since = -1;
    _reader = std::make_unique<Reader>(ReaderConfig{_config.symbol});
    // Its history up to the frame before this one; this frame follows below.
    const std::size_t oldest = (_head + _capacity - _count) % _capacity;
    for (std::size_t k = 0; k + 1 < _count; ++k) {
      const std::size_t at = (oldest + k) % _capacity;
      _reader->push(_times[at], _history[static_cast<std::size_t>(*_chosen) * _capacity + at]);
    }
  }

  if (_chosen && _reader) {
    const auto index = static_cast<std::size_t>(*_chosen);
    _state.reader = _reader->push(t, _values[index]);
    _state.sample = _values[index];
    const int column = *_chosen % _columns;
    const int row = *_chosen / _columns;
    _state.tile = TileRect{column * _config.tile, row * _config.tile, _config.tile, _config.tile};
  } else {
    _state.reader = ReaderState{};
    _state.tile.reset();
    _state.sample = _values[static_cast<std::size_t>((_rows / 2) * _columns + _columns / 2)];
  }
  return _state;
}

}  // namespace rpiledconfig::reader
