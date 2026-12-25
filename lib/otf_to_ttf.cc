/*  This file is part of assfonts.
 *
 *  assfonts is free software: you can redistribute it and/or
 *  modify it under the terms of the GNU General Public License
 *  as published by the Free Software Foundation,
 *  either version 3 of the License,
 *  or (at your option) any later version.
 *
 *  assfonts is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty
 *  of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 *  See the GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public
 *  License along with assfonts. If not, see <https://www.gnu.org/licenses/>.
 *
 *  written by wyzdwdz (https://github.com/wyzdwdz)
 */

#include "otf_to_ttf.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <map>
#include <utility>
#include <vector>

namespace ass {

namespace {

constexpr hb_tag_t kTagCff = HB_TAG('C', 'F', 'F', ' ');
constexpr hb_tag_t kTagCff2 = HB_TAG('C', 'F', 'F', '2');
constexpr hb_tag_t kTagGlyf = HB_TAG('g', 'l', 'y', 'f');
constexpr hb_tag_t kTagLoca = HB_TAG('l', 'o', 'c', 'a');
constexpr hb_tag_t kTagHead = HB_TAG('h', 'e', 'a', 'd');
constexpr hb_tag_t kTagHhea = HB_TAG('h', 'h', 'e', 'a');
constexpr hb_tag_t kTagHmtx = HB_TAG('h', 'm', 't', 'x');
constexpr hb_tag_t kTagMaxp = HB_TAG('m', 'a', 'x', 'p');
constexpr hb_tag_t kTagPost = HB_TAG('p', 'o', 's', 't');
constexpr hb_tag_t kTagVorg = HB_TAG('V', 'O', 'R', 'G');
constexpr hb_tag_t kTagDsig = HB_TAG('D', 'S', 'I', 'G');
constexpr hb_tag_t kTagFvar = HB_TAG('f', 'v', 'a', 'r');
constexpr hb_tag_t kTagAvar = HB_TAG('a', 'v', 'a', 'r');
constexpr hb_tag_t kTagHvar = HB_TAG('H', 'V', 'A', 'R');
constexpr hb_tag_t kTagVvar = HB_TAG('V', 'V', 'A', 'R');
constexpr hb_tag_t kTagMvar = HB_TAG('M', 'V', 'A', 'R');
constexpr hb_tag_t kTagGvar = HB_TAG('g', 'v', 'a', 'r');
constexpr hb_tag_t kTagCvar = HB_TAG('c', 'v', 'a', 'r');

constexpr uint8_t kFlagOnCurve = 0x01;
constexpr uint8_t kFlagXShort = 0x02;
constexpr uint8_t kFlagYShort = 0x04;
constexpr uint8_t kFlagRepeat = 0x08;
constexpr uint8_t kFlagXSameOrPos = 0x10;
constexpr uint8_t kFlagYSameOrPos = 0x20;

struct PointD {
  double x = 0.0;
  double y = 0.0;
};

struct PointI {
  int16_t x = 0;
  int16_t y = 0;
  bool on_curve = true;
};

struct FloatPoint {
  double x = 0.0;
  double y = 0.0;
  bool on_curve = true;
};

enum class SegmentType { kLine, kQuad, kCubic };

struct Segment {
  SegmentType type;
  PointD p0;
  PointD p1;
  PointD p2;
  PointD p3;
};

struct RawContour {
  PointD start;
  PointD current;
  std::vector<Segment> segments;
  bool closed = false;
};

struct GlyphCollector {
  std::vector<RawContour> contours;
  bool in_contour = false;

  void CloseCurrentIfNeeded() {
    if (!in_contour || contours.empty()) {
      return;
    }
    RawContour& c = contours.back();
    if (!c.closed) {
      const double dx = c.current.x - c.start.x;
      const double dy = c.current.y - c.start.y;
      if (std::hypot(dx, dy) > 1e-5) {
        Segment seg{};
        seg.type = SegmentType::kLine;
        seg.p0 = c.current;
        seg.p1 = c.start;
        c.segments.push_back(seg);
        c.current = c.start;
      }
      c.closed = true;
    }
    in_contour = false;
  }
};

struct GlyphBounds {
  bool is_empty = true;
  int16_t x_min = 0;
  int16_t y_min = 0;
  int16_t x_max = 0;
  int16_t y_max = 0;
};

class ScopedHbFont {
 public:
  explicit ScopedHbFont(hb_font_t* font) : font_(font) {}
  ~ScopedHbFont() {
    if (font_ != nullptr) {
      hb_font_destroy(font_);
    }
  }
  ScopedHbFont(const ScopedHbFont&) = delete;
  ScopedHbFont& operator=(const ScopedHbFont&) = delete;
  hb_font_t* get() const { return font_; }

 private:
  hb_font_t* font_;
};

class ScopedHbDrawFuncs {
 public:
  explicit ScopedHbDrawFuncs(hb_draw_funcs_t* funcs) : funcs_(funcs) {}
  ~ScopedHbDrawFuncs() {
    if (funcs_ != nullptr) {
      hb_draw_funcs_destroy(funcs_);
    }
  }
  ScopedHbDrawFuncs(const ScopedHbDrawFuncs&) = delete;
  ScopedHbDrawFuncs& operator=(const ScopedHbDrawFuncs&) = delete;
  hb_draw_funcs_t* get() const { return funcs_; }

 private:
  hb_draw_funcs_t* funcs_;
};

class ScopedHbBlob {
 public:
  explicit ScopedHbBlob(hb_blob_t* blob) : blob_(blob) {}
  ~ScopedHbBlob() {
    if (blob_ != nullptr) {
      hb_blob_destroy(blob_);
    }
  }
  ScopedHbBlob(const ScopedHbBlob&) = delete;
  ScopedHbBlob& operator=(const ScopedHbBlob&) = delete;
  hb_blob_t* get() const { return blob_; }

 private:
  hb_blob_t* blob_;
};

bool HasTable(hb_face_t* face, hb_tag_t tag) {
  ScopedHbBlob blob(hb_face_reference_table(face, tag));
  return blob.get() != nullptr && hb_blob_get_length(blob.get()) > 0;
}

void DrawMoveTo(hb_draw_funcs_t*, void* draw_data, hb_draw_state_t*, float to_x,
                float to_y, void*) {
  auto* collector = static_cast<GlyphCollector*>(draw_data);
  collector->CloseCurrentIfNeeded();
  RawContour contour;
  contour.start = {to_x, to_y};
  contour.current = {to_x, to_y};
  collector->contours.push_back(std::move(contour));
  collector->in_contour = true;
}

void DrawLineTo(hb_draw_funcs_t*, void* draw_data, hb_draw_state_t*, float to_x,
                float to_y, void*) {
  auto* collector = static_cast<GlyphCollector*>(draw_data);
  if (!collector->in_contour || collector->contours.empty()) {
    return;
  }
  RawContour& c = collector->contours.back();
  Segment seg{};
  seg.type = SegmentType::kLine;
  seg.p0 = c.current;
  seg.p1 = {to_x, to_y};
  c.segments.push_back(seg);
  c.current = {to_x, to_y};
}

void DrawQuadTo(hb_draw_funcs_t*, void* draw_data, hb_draw_state_t*,
                float control_x, float control_y, float to_x, float to_y,
                void*) {
  auto* collector = static_cast<GlyphCollector*>(draw_data);
  if (!collector->in_contour || collector->contours.empty()) {
    return;
  }
  RawContour& c = collector->contours.back();
  Segment seg{};
  seg.type = SegmentType::kQuad;
  seg.p0 = c.current;
  seg.p1 = {control_x, control_y};
  seg.p2 = {to_x, to_y};
  c.segments.push_back(seg);
  c.current = {to_x, to_y};
}

void DrawCubicTo(hb_draw_funcs_t*, void* draw_data, hb_draw_state_t*,
                 float control1_x, float control1_y, float control2_x,
                 float control2_y, float to_x, float to_y, void*) {
  auto* collector = static_cast<GlyphCollector*>(draw_data);
  if (!collector->in_contour || collector->contours.empty()) {
    return;
  }
  RawContour& c = collector->contours.back();
  Segment seg{};
  seg.type = SegmentType::kCubic;
  seg.p0 = c.current;
  seg.p1 = {control1_x, control1_y};
  seg.p2 = {control2_x, control2_y};
  seg.p3 = {to_x, to_y};
  c.segments.push_back(seg);
  c.current = {to_x, to_y};
}

void DrawClosePath(hb_draw_funcs_t*, void* draw_data, hb_draw_state_t*, void*) {
  auto* collector = static_cast<GlyphCollector*>(draw_data);
  collector->CloseCurrentIfNeeded();
}

void AppendU8(std::string& out, uint8_t v) {
  out.push_back(static_cast<char>(v));
}

void AppendU16(std::string& out, uint16_t v) {
  out.push_back(static_cast<char>((v >> 8) & 0xFF));
  out.push_back(static_cast<char>(v & 0xFF));
}

void AppendI16(std::string& out, int16_t v) {
  AppendU16(out, static_cast<uint16_t>(v));
}

void AppendU32(std::string& out, uint32_t v) {
  out.push_back(static_cast<char>((v >> 24) & 0xFF));
  out.push_back(static_cast<char>((v >> 16) & 0xFF));
  out.push_back(static_cast<char>((v >> 8) & 0xFF));
  out.push_back(static_cast<char>(v & 0xFF));
}

uint16_t ReadU16(const std::string& buf, size_t offset) {
  return static_cast<uint16_t>(
      (static_cast<uint16_t>(static_cast<uint8_t>(buf[offset])) << 8) |
      static_cast<uint16_t>(static_cast<uint8_t>(buf[offset + 1])));
}

void WriteU16(std::string& buf, size_t offset, uint16_t v) {
  buf[offset] = static_cast<char>((v >> 8) & 0xFF);
  buf[offset + 1] = static_cast<char>(v & 0xFF);
}

void WriteI16(std::string& buf, size_t offset, int16_t v) {
  WriteU16(buf, offset, static_cast<uint16_t>(v));
}

void WriteU32(std::string& buf, size_t offset, uint32_t v) {
  buf[offset] = static_cast<char>((v >> 24) & 0xFF);
  buf[offset + 1] = static_cast<char>((v >> 16) & 0xFF);
  buf[offset + 2] = static_cast<char>((v >> 8) & 0xFF);
  buf[offset + 3] = static_cast<char>(v & 0xFF);
}

int16_t ClampToI16(int64_t v) {
  if (v < std::numeric_limits<int16_t>::min()) {
    return std::numeric_limits<int16_t>::min();
  }
  if (v > std::numeric_limits<int16_t>::max()) {
    return std::numeric_limits<int16_t>::max();
  }
  return static_cast<int16_t>(v);
}

uint32_t CalcChecksum(const char* data, size_t len) {
  uint32_t sum = 0;
  size_t i = 0;
  for (; i + 4 <= len; i += 4) {
    const uint32_t word =
        (static_cast<uint32_t>(static_cast<uint8_t>(data[i])) << 24) |
        (static_cast<uint32_t>(static_cast<uint8_t>(data[i + 1])) << 16) |
        (static_cast<uint32_t>(static_cast<uint8_t>(data[i + 2])) << 8) |
        static_cast<uint32_t>(static_cast<uint8_t>(data[i + 3]));
    sum += word;
  }
  if (i < len) {
    uint32_t word = 0;
    for (size_t j = 0; j < len - i; ++j) {
      word |= static_cast<uint32_t>(static_cast<uint8_t>(data[i + j]))
              << (24 - j * 8);
    }
    sum += word;
  }
  return sum;
}

double PointToLineDistance(const PointD& p, const PointD& a, const PointD& b) {
  const double dx = b.x - a.x;
  const double dy = b.y - a.y;
  const double len = std::hypot(dx, dy);
  if (len < 1e-9) {
    return std::hypot(p.x - a.x, p.y - a.y);
  }
  return std::fabs(dx * (a.y - p.y) - (a.x - p.x) * dy) / len;
}

void AppendCubicAsQuadratics(const Segment& seg, double max_err,
                             std::vector<FloatPoint>& pts) {
  const PointD p0 = seg.p0;
  const PointD p1 = seg.p1;
  const PointD p2 = seg.p2;
  const PointD p3 = seg.p3;

  const double ax = p3.x - 3.0 * p2.x + 3.0 * p1.x - p0.x;
  const double ay = p3.y - 3.0 * p2.y + 3.0 * p1.y - p0.y;
  const double bx = 3.0 * (p2.x - 2.0 * p1.x + p0.x);
  const double by = 3.0 * (p2.y - 2.0 * p1.y + p0.y);
  const double cx = 3.0 * (p1.x - p0.x);
  const double cy = 3.0 * (p1.y - p0.y);
  const double dx = p0.x;
  const double dy = p0.y;

  const double a_norm = std::hypot(ax, ay);
  if (a_norm < 1e-6 &&
      PointToLineDistance(p1, p0, p3) <= 1e-4 &&
      PointToLineDistance(p2, p0, p3) <= 1e-4) {
    pts.push_back({p3.x, p3.y, true});
    return;
  }

  constexpr double kInv12Sqrt3 = 1.0 / (12.0 * 1.7320508075688772);
  int n = 1;
  const double ratio = a_norm * kInv12Sqrt3 / max_err;
  if (ratio > 1.0) {
    n = static_cast<int>(std::ceil(std::cbrt(ratio)));
    if (n > 64) {
      n = 64;
    }
  }

  auto eval = [&](double t) -> PointD {
    return {((ax * t + bx) * t + cx) * t + dx,
            ((ay * t + by) * t + cy) * t + dy};
  };
  auto deriv = [&](double t) -> PointD {
    return {(3.0 * ax * t + 2.0 * bx) * t + cx,
            (3.0 * ay * t + 2.0 * by) * t + cy};
  };

  const double h = 1.0 / static_cast<double>(n);
  for (int k = 0; k < n; ++k) {
    const double t0 = static_cast<double>(k) * h;
    const double t1 = (k == n - 1) ? 1.0 : static_cast<double>(k + 1) * h;
    const PointD s0 = (k == 0) ? p0 : eval(t0);
    const PointD s3 = (k == n - 1) ? p3 : eval(t1);
    const PointD d0 = deriv(t0);
    const PointD d1 = deriv(t1);
    const PointD s1 = {s0.x + (h / 3.0) * d0.x, s0.y + (h / 3.0) * d0.y};
    const PointD s2 = {s3.x - (h / 3.0) * d1.x, s3.y - (h / 3.0) * d1.y};
    const PointD qk = {0.75 * (s1.x + s2.x) - 0.25 * (s0.x + s3.x),
                       0.75 * (s1.y + s2.y) - 0.25 * (s0.y + s3.y)};
    pts.push_back({qk.x, qk.y, false});
  }
  pts.push_back({p3.x, p3.y, true});
}

bool ConvertContour(const RawContour& raw, double max_err,
                    std::vector<PointI>& out_pts, std::string& error_msg) {
  if (raw.segments.empty()) {
    out_pts.clear();
    return true;
  }

  std::vector<FloatPoint> pts;
  pts.reserve(raw.segments.size() * 2);
  for (const auto& seg : raw.segments) {
    switch (seg.type) {
      case SegmentType::kLine:
        pts.push_back({seg.p1.x, seg.p1.y, true});
        break;
      case SegmentType::kQuad:
        pts.push_back({seg.p1.x, seg.p1.y, false});
        pts.push_back({seg.p2.x, seg.p2.y, true});
        break;
      case SegmentType::kCubic:
        AppendCubicAsQuadratics(seg, max_err, pts);
        break;
    }
  }

  if (pts.empty()) {
    out_pts.clear();
    return true;
  }

  // Rotate the closing point (which is the contour start, on-curve) to index 0.
  std::rotate(pts.rbegin(), pts.rbegin() + 1, pts.rend());
  // Reverse winding direction: CFF uses CCW outer contours, TrueType uses CW.
  if (pts.size() > 2) {
    std::reverse(pts.begin() + 1, pts.end());
  }

  std::vector<PointI> rounded;
  rounded.reserve(pts.size());
  for (const auto& p : pts) {
    const long long rx = std::llround(p.x);
    const long long ry = std::llround(p.y);
    if (rx < std::numeric_limits<int16_t>::min() ||
        rx > std::numeric_limits<int16_t>::max() ||
        ry < std::numeric_limits<int16_t>::min() ||
        ry > std::numeric_limits<int16_t>::max()) {
      error_msg = "Glyph coordinate exceeds int16 range";
      return false;
    }
    PointI pt{static_cast<int16_t>(rx), static_cast<int16_t>(ry), p.on_curve};
    if (!rounded.empty() && rounded.back().on_curve && pt.on_curve &&
        rounded.back().x == pt.x && rounded.back().y == pt.y) {
      continue;
    }
    rounded.push_back(pt);
  }

  while (rounded.size() > 1 && rounded.front().on_curve &&
         rounded.back().on_curve && rounded.front().x == rounded.back().x &&
         rounded.front().y == rounded.back().y) {
    rounded.pop_back();
  }

  if (rounded.size() < 2) {
    out_pts.clear();
    return true;
  }
  if (rounded.size() == 2 && rounded[0].x == rounded[1].x &&
      rounded[0].y == rounded[1].y) {
    out_pts.clear();
    return true;
  }

  out_pts = std::move(rounded);
  return true;
}

bool EncodeDelta(int32_t delta, uint8_t short_bit, uint8_t same_or_pos_bit,
                 uint8_t& flag, std::string& coords) {
  if (delta == 0) {
    flag |= same_or_pos_bit;
  } else if (delta >= -255 && delta <= 255) {
    flag |= short_bit;
    if (delta > 0) {
      flag |= same_or_pos_bit;
      AppendU8(coords, static_cast<uint8_t>(delta));
    } else {
      AppendU8(coords, static_cast<uint8_t>(-delta));
    }
  } else {
    if (delta < std::numeric_limits<int16_t>::min() ||
        delta > std::numeric_limits<int16_t>::max()) {
      return false;
    }
    AppendI16(coords, static_cast<int16_t>(delta));
  }
  return true;
}

bool EncodeSimpleGlyph(const std::vector<std::vector<PointI>>& contours,
                       std::string& glyf, GlyphBounds& bounds,
                       std::string& error_msg) {
  if (contours.empty()) {
    bounds = GlyphBounds{};
    return true;
  }

  if (contours.size() > static_cast<size_t>(
                            std::numeric_limits<int16_t>::max())) {
    error_msg = "Glyph exceeds maximum contour count";
    return false;
  }

  size_t total_points = 0;
  int16_t x_min = std::numeric_limits<int16_t>::max();
  int16_t y_min = std::numeric_limits<int16_t>::max();
  int16_t x_max = std::numeric_limits<int16_t>::min();
  int16_t y_max = std::numeric_limits<int16_t>::min();

  for (const auto& c : contours) {
    total_points += c.size();
    for (const auto& p : c) {
      x_min = std::min(x_min, p.x);
      y_min = std::min(y_min, p.y);
      x_max = std::max(x_max, p.x);
      y_max = std::max(y_max, p.y);
    }
  }

  if (total_points > std::numeric_limits<uint16_t>::max()) {
    error_msg = "Glyph exceeds maximum point count";
    return false;
  }

  bounds.is_empty = false;
  bounds.x_min = x_min;
  bounds.y_min = y_min;
  bounds.x_max = x_max;
  bounds.y_max = y_max;

  AppendI16(glyf, static_cast<int16_t>(contours.size()));
  AppendI16(glyf, x_min);
  AppendI16(glyf, y_min);
  AppendI16(glyf, x_max);
  AppendI16(glyf, y_max);

  uint16_t end_pt = 0;
  for (const auto& c : contours) {
    end_pt = static_cast<uint16_t>(end_pt + c.size() - 1);
    AppendU16(glyf, end_pt);
    ++end_pt;
  }

  // instructionLength = 0 (unhinted TrueType outlines)
  AppendU16(glyf, 0);

  std::vector<uint8_t> raw_flags;
  raw_flags.reserve(total_points);
  std::string x_coords;
  std::string y_coords;
  x_coords.reserve(total_points * 2);
  y_coords.reserve(total_points * 2);

  int32_t prev_x = 0;
  int32_t prev_y = 0;
  for (const auto& c : contours) {
    for (const auto& p : c) {
      uint8_t flag = p.on_curve ? kFlagOnCurve : 0;
      const int32_t dx = static_cast<int32_t>(p.x) - prev_x;
      const int32_t dy = static_cast<int32_t>(p.y) - prev_y;
      if (!EncodeDelta(dx, kFlagXShort, kFlagXSameOrPos, flag, x_coords) ||
          !EncodeDelta(dy, kFlagYShort, kFlagYSameOrPos, flag, y_coords)) {
        error_msg = "Glyph coordinate delta exceeds int16 range";
        return false;
      }
      raw_flags.push_back(flag);
      prev_x = p.x;
      prev_y = p.y;
    }
  }

  for (size_t i = 0; i < raw_flags.size();) {
    const uint8_t flag = raw_flags[i];
    size_t run = 1;
    while (i + run < raw_flags.size() && raw_flags[i + run] == flag &&
           run < 256) {
      ++run;
    }
    if (run > 1) {
      AppendU8(glyf, static_cast<uint8_t>(flag | kFlagRepeat));
      AppendU8(glyf, static_cast<uint8_t>(run - 1));
    } else {
      AppendU8(glyf, flag);
    }
    i += run;
  }

  glyf.append(x_coords);
  glyf.append(y_coords);

  if ((glyf.size() & 1u) != 0) {
    AppendU8(glyf, 0);
  }
  return true;
}

bool ShouldDropTable(hb_tag_t tag, bool drop_variation_tables) {
  if (tag == kTagCff || tag == kTagCff2 || tag == kTagVorg || tag == kTagDsig) {
    return true;
  }
  if (drop_variation_tables &&
      (tag == kTagFvar || tag == kTagAvar || tag == kTagHvar ||
       tag == kTagVvar || tag == kTagMvar || tag == kTagGvar ||
       tag == kTagCvar)) {
    return true;
  }
  return false;
}

std::string BuildMaxpV1(uint16_t num_glyphs, uint16_t max_points,
                        uint16_t max_contours) {
  std::string maxp;
  maxp.reserve(32);
  AppendU32(maxp, 0x00010000u);
  AppendU16(maxp, num_glyphs);
  AppendU16(maxp, max_points);
  AppendU16(maxp, max_contours);
  AppendU16(maxp, 0);  // maxCompositePoints
  AppendU16(maxp, 0);  // maxCompositeContours
  AppendU16(maxp, 2);  // maxZones
  for (int i = 0; i < 9; ++i) {
    AppendU16(maxp, 0);
  }
  return maxp;
}

std::string BuildMinimalPostV3() {
  std::string post;
  post.reserve(32);
  AppendU32(post, 0x00030000u);
  for (int i = 0; i < 7; ++i) {
    AppendU32(post, 0);
  }
  return post;
}

void UpdateHheaAndHmtx(const std::vector<GlyphBounds>& glyph_bounds,
                       std::string& hhea, std::string& hmtx) {
  if (hhea.size() < 36 || hmtx.empty()) {
    return;
  }
  const uint16_t num_hmetrics = ReadU16(hhea, 34);
  const size_t num_glyphs = glyph_bounds.size();
  if (num_hmetrics == 0 || num_hmetrics > num_glyphs) {
    return;
  }
  const size_t required_hmtx =
      static_cast<size_t>(num_hmetrics) * 4 +
      (num_glyphs - num_hmetrics) * 2;
  if (hmtx.size() < required_hmtx) {
    return;
  }

  const uint16_t last_aw =
      ReadU16(hmtx, static_cast<size_t>(num_hmetrics - 1) * 4);
  bool has_non_empty = false;
  int64_t min_lsb = std::numeric_limits<int64_t>::max();
  int64_t min_rsb = std::numeric_limits<int64_t>::max();
  int64_t max_extent = std::numeric_limits<int64_t>::min();

  for (size_t gid = 0; gid < num_glyphs; ++gid) {
    const GlyphBounds& gb = glyph_bounds[gid];
    if (gb.is_empty) {
      continue;
    }

    uint16_t aw = last_aw;
    size_t lsb_offset = 0;
    if (gid < num_hmetrics) {
      aw = ReadU16(hmtx, gid * 4);
      lsb_offset = gid * 4 + 2;
    } else {
      lsb_offset = static_cast<size_t>(num_hmetrics) * 4 +
                   (gid - num_hmetrics) * 2;
    }

    WriteI16(hmtx, lsb_offset, gb.x_min);

    const int64_t lsb = gb.x_min;
    const int64_t extent =
        lsb + (static_cast<int64_t>(gb.x_max) - static_cast<int64_t>(gb.x_min));
    const int64_t rsb = static_cast<int64_t>(aw) - extent;

    has_non_empty = true;
    min_lsb = std::min(min_lsb, lsb);
    min_rsb = std::min(min_rsb, rsb);
    max_extent = std::max(max_extent, extent);
  }

  if (has_non_empty) {
    WriteI16(hhea, 12, ClampToI16(min_lsb));
    WriteI16(hhea, 14, ClampToI16(min_rsb));
    WriteI16(hhea, 16, ClampToI16(max_extent));
  } else {
    WriteI16(hhea, 12, 0);
    WriteI16(hhea, 14, 0);
    WriteI16(hhea, 16, 0);
  }
}

bool AssembleSfnt(std::map<hb_tag_t, std::string>& tables,
                  std::string& out_ttf, std::string& error_msg) {
  if (tables.empty() ||
      tables.size() > std::numeric_limits<uint16_t>::max()) {
    error_msg = "Invalid table count";
    return false;
  }

  const uint16_t num_tables = static_cast<uint16_t>(tables.size());
  uint16_t max_pow2 = 1;
  uint16_t entry_selector = 0;
  while (static_cast<uint32_t>(max_pow2) * 2u <= num_tables) {
    max_pow2 = static_cast<uint16_t>(max_pow2 * 2);
    ++entry_selector;
  }
  const uint16_t search_range = static_cast<uint16_t>(max_pow2 * 16);
  const uint16_t range_shift =
      static_cast<uint16_t>(num_tables * 16 - search_range);

  size_t total_size = 12 + static_cast<size_t>(num_tables) * 16;
  for (const auto& entry : tables) {
    total_size += (entry.second.size() + 3u) & ~static_cast<size_t>(3u);
  }

  out_ttf.clear();
  out_ttf.reserve(total_size);
  AppendU32(out_ttf, 0x00010000u);
  AppendU16(out_ttf, num_tables);
  AppendU16(out_ttf, search_range);
  AppendU16(out_ttf, entry_selector);
  AppendU16(out_ttf, range_shift);

  const size_t records_offset = out_ttf.size();
  out_ttf.append(static_cast<size_t>(num_tables) * 16, '\0');

  size_t record_index = 0;
  size_t head_offset = 0;
  bool found_head = false;
  for (const auto& entry : tables) {
    const hb_tag_t tag = entry.first;
    const std::string& body = entry.second;
    const size_t table_offset = out_ttf.size();
    const uint32_t table_len = static_cast<uint32_t>(body.size());
    const uint32_t checksum = CalcChecksum(body.data(), body.size());

    if (tag == kTagHead) {
      head_offset = table_offset;
      found_head = true;
    }

    const size_t rec_pos = records_offset + record_index * 16;
    WriteU32(out_ttf, rec_pos, tag);
    WriteU32(out_ttf, rec_pos + 4, checksum);
    WriteU32(out_ttf, rec_pos + 8, static_cast<uint32_t>(table_offset));
    WriteU32(out_ttf, rec_pos + 12, table_len);

    out_ttf.append(body);
    const size_t pad = (4u - (body.size() & 3u)) & 3u;
    if (pad > 0) {
      out_ttf.append(pad, '\0');
    }
    ++record_index;
  }

  if (!found_head || tables[kTagHead].size() < 54) {
    error_msg = "Missing or invalid head table";
    return false;
  }

  const uint32_t whole_sum = CalcChecksum(out_ttf.data(), out_ttf.size());
  WriteU32(out_ttf, head_offset + 8, 0xB1B0AFBAu - whole_sum);
  return true;
}

}  // namespace

bool IsCffFont(hb_face_t* face) {
  if (face == nullptr) {
    return false;
  }
  if (HasTable(face, kTagGlyf)) {
    return false;
  }
  return HasTable(face, kTagCff) || HasTable(face, kTagCff2);
}

bool ConvertOtfToTtf(hb_face_t* face, std::string& out_ttf,
                     std::string& error_msg) {
  out_ttf.clear();
  error_msg.clear();

  if (face == nullptr) {
    error_msg = "Null font face";
    return false;
  }
  if (!IsCffFont(face)) {
    error_msg = "Font does not contain CFF/CFF2 outlines";
    return false;
  }

  const unsigned int num_glyphs_u = hb_face_get_glyph_count(face);
  if (num_glyphs_u == 0 || num_glyphs_u > 65535u) {
    error_msg = "Unsupported glyph count";
    return false;
  }
  const uint16_t num_glyphs = static_cast<uint16_t>(num_glyphs_u);

  unsigned int upem = hb_face_get_upem(face);
  if (upem == 0) {
    upem = 1000;
  }
  const double max_err =
      std::max(0.5, static_cast<double>(upem) / 1000.0);

  ScopedHbFont font(hb_font_create(face));
  if (font.get() == nullptr) {
    error_msg = "Failed to create HarfBuzz font";
    return false;
  }
  hb_font_set_scale(font.get(), static_cast<int>(upem), static_cast<int>(upem));

  ScopedHbDrawFuncs draw_funcs(hb_draw_funcs_create());
  if (draw_funcs.get() == nullptr) {
    error_msg = "Failed to create HarfBuzz draw funcs";
    return false;
  }
  hb_draw_funcs_set_move_to_func(draw_funcs.get(), DrawMoveTo, nullptr,
                                 nullptr);
  hb_draw_funcs_set_line_to_func(draw_funcs.get(), DrawLineTo, nullptr,
                                 nullptr);
  hb_draw_funcs_set_quadratic_to_func(draw_funcs.get(), DrawQuadTo, nullptr,
                                      nullptr);
  hb_draw_funcs_set_cubic_to_func(draw_funcs.get(), DrawCubicTo, nullptr,
                                  nullptr);
  hb_draw_funcs_set_close_path_func(draw_funcs.get(), DrawClosePath, nullptr,
                                    nullptr);
  hb_draw_funcs_make_immutable(draw_funcs.get());

  std::string glyf;
  std::vector<uint32_t> glyph_offsets;
  glyph_offsets.reserve(static_cast<size_t>(num_glyphs) + 1);
  std::vector<GlyphBounds> glyph_bounds(num_glyphs);

  bool has_any_outline = false;
  int16_t global_x_min = std::numeric_limits<int16_t>::max();
  int16_t global_y_min = std::numeric_limits<int16_t>::max();
  int16_t global_x_max = std::numeric_limits<int16_t>::min();
  int16_t global_y_max = std::numeric_limits<int16_t>::min();
  uint16_t max_points = 0;
  uint16_t max_contours = 0;

  for (uint32_t gid = 0; gid < num_glyphs; ++gid) {
    if (glyf.size() > std::numeric_limits<uint32_t>::max()) {
      error_msg = "glyf table exceeds 4 GB limit";
      return false;
    }
    glyph_offsets.push_back(static_cast<uint32_t>(glyf.size()));

    GlyphCollector collector;
    hb_font_draw_glyph(font.get(), gid, draw_funcs.get(), &collector);
    collector.CloseCurrentIfNeeded();

    std::vector<std::vector<PointI>> ttf_contours;
    ttf_contours.reserve(collector.contours.size());
    size_t glyph_points = 0;
    for (const auto& raw_contour : collector.contours) {
      std::vector<PointI> converted;
      if (!ConvertContour(raw_contour, max_err, converted, error_msg)) {
        return false;
      }
      if (!converted.empty()) {
        glyph_points += converted.size();
        ttf_contours.push_back(std::move(converted));
      }
    }

    if (!EncodeSimpleGlyph(ttf_contours, glyf, glyph_bounds[gid], error_msg)) {
      return false;
    }

    if (!glyph_bounds[gid].is_empty) {
      has_any_outline = true;
      global_x_min = std::min(global_x_min, glyph_bounds[gid].x_min);
      global_y_min = std::min(global_y_min, glyph_bounds[gid].y_min);
      global_x_max = std::max(global_x_max, glyph_bounds[gid].x_max);
      global_y_max = std::max(global_y_max, glyph_bounds[gid].y_max);
      max_points =
          std::max(max_points, static_cast<uint16_t>(glyph_points));
      max_contours = std::max(
          max_contours, static_cast<uint16_t>(ttf_contours.size()));
    }
  }
  if (glyf.size() > std::numeric_limits<uint32_t>::max()) {
    error_msg = "glyf table exceeds 4 GB limit";
    return false;
  }
  glyph_offsets.push_back(static_cast<uint32_t>(glyf.size()));

  const int16_t index_to_loc_format = (glyf.size() <= 0x1FFFEu) ? 0 : 1;
  std::string loca;
  if (index_to_loc_format == 0) {
    loca.reserve(glyph_offsets.size() * 2);
    for (uint32_t off : glyph_offsets) {
      AppendU16(loca, static_cast<uint16_t>(off / 2u));
    }
  } else {
    loca.reserve(glyph_offsets.size() * 4);
    for (uint32_t off : glyph_offsets) {
      AppendU32(loca, off);
    }
  }

  std::vector<hb_tag_t> tags;
  unsigned int start_offset = 0;
  constexpr unsigned int kChunkSize = 64;
  while (true) {
    unsigned int count = kChunkSize;
    hb_tag_t chunk[kChunkSize];
    hb_face_get_table_tags(face, start_offset, &count, chunk);
    if (count == 0) {
      break;
    }
    tags.insert(tags.end(), chunk, chunk + count);
    start_offset += count;
    if (count < kChunkSize) {
      break;
    }
  }

  const bool has_fvar = std::find(tags.begin(), tags.end(), kTagFvar) !=
                        tags.end();

  std::map<hb_tag_t, std::string> tables;
  for (hb_tag_t tag : tags) {
    if (ShouldDropTable(tag, has_fvar)) {
      continue;
    }
    ScopedHbBlob blob(hb_face_reference_table(face, tag));
    if (blob.get() == nullptr) {
      continue;
    }
    unsigned int len = 0;
    const char* data = hb_blob_get_data(blob.get(), &len);
    if (data == nullptr && len > 0) {
      continue;
    }
    tables[tag] = (len == 0) ? std::string() : std::string(data, len);
  }

  auto head_it = tables.find(kTagHead);
  if (head_it == tables.end() || head_it->second.size() < 54) {
    error_msg = "Missing or invalid head table";
    return false;
  }
  std::string& head = head_it->second;
  WriteU32(head, 8, 0);
  if (has_any_outline) {
    WriteI16(head, 36, global_x_min);
    WriteI16(head, 38, global_y_min);
    WriteI16(head, 40, global_x_max);
    WriteI16(head, 42, global_y_max);
  } else {
    WriteI16(head, 36, 0);
    WriteI16(head, 38, 0);
    WriteI16(head, 40, 0);
    WriteI16(head, 42, 0);
  }
  WriteI16(head, 50, index_to_loc_format);
  WriteI16(head, 52, 0);

  if (glyf.empty()) {
    glyf.push_back('\0');
  }
  tables[kTagGlyf] = std::move(glyf);
  tables[kTagLoca] = std::move(loca);
  tables[kTagMaxp] = BuildMaxpV1(num_glyphs, max_points, max_contours);

  auto hhea_it = tables.find(kTagHhea);
  auto hmtx_it = tables.find(kTagHmtx);
  if (hhea_it != tables.end() && hmtx_it != tables.end()) {
    UpdateHheaAndHmtx(glyph_bounds, hhea_it->second, hmtx_it->second);
  }

  if (tables.find(kTagPost) == tables.end()) {
    tables[kTagPost] = BuildMinimalPostV3();
  }

  return AssembleSfnt(tables, out_ttf, error_msg);
}

}  // namespace ass
