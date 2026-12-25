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

#ifndef ASSFONTS_OTF_TO_TTF_H_
#define ASSFONTS_OTF_TO_TTF_H_

#include <string>

#include <harfbuzz/hb.h>

namespace ass {

// Returns true if the face contains CFF/CFF2 outlines and no TrueType glyf
// table.
bool IsCffFont(hb_face_t* face);

// Converts a CFF/CFF2 OpenType face to a static TrueType (glyf/loca) font
// binary. Preserves glyph IDs so cmap, GSUB, GPOS, name, and metrics tables
// stay intact.
bool ConvertOtfToTtf(hb_face_t* face, std::string& out_ttf,
                     std::string& error_msg);

}  // namespace ass

#endif
