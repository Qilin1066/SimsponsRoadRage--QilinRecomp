// Corner HUD placement in guest framebuffer pixels; independent of the GPU.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace qilin::host::hud {

using Rect = std::array<float, 4>;  // left, right, top, bottom
struct Offset { float x = 0, y = 0; };
struct Vertex { float x, y, u, v; };

// Clip a sprite quad to its texture's visible alpha rectangle. Transparent
// tile padding must not become an anchor for the assembled HUD group.
inline Rect alpha_extent(const std::array<Vertex, 4>& quad, const Rect& alpha) {
    std::array<Vertex, 12> polygon{}, next{};
    std::copy(quad.begin(), quad.end(), polygon.begin());
    std::size_t count = 4;
    for (unsigned edge = 0; edge < 4 && count; ++edge) {
        const bool u = edge < 2, lower = (edge % 2) == 0;
        const float bound = alpha[edge];
        const auto distance = [&](const Vertex& p) { return ((u ? p.u : p.v) - bound) * (lower ? 1.0f : -1.0f); };
        std::size_t used = 0;
        for (std::size_t i = 0; i < count; ++i) {
            const Vertex a = polygon[i], b = polygon[(i + 1) % count];
            const float da = distance(a), db = distance(b);
            if (used + 2 > next.size()) return {};  // malformed/non-convex input
            if (da >= 0) next[used++] = a;
            if ((da < 0) != (db < 0)) {
                const float t = da / (da - db);
                next[used++] = {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t,
                                a.u + (b.u - a.u) * t, a.v + (b.v - a.v) * t};
            }
        }
        polygon = next;
        count = used;
    }
    if (!count) return {};
    Rect bounds = {INFINITY, -INFINITY, INFINITY, -INFINITY};
    for (std::size_t i = 0; i < count; ++i) {
        bounds[0] = std::min(bounds[0], polygon[i].x), bounds[1] = std::max(bounds[1], polygon[i].x);
        bounds[2] = std::min(bounds[2], polygon[i].y), bounds[3] = std::max(bounds[3], polygon[i].y);
    }
    return bounds;
}

inline bool gui_projection(float cotangent, float aspect, bool depth_test, bool alpha_blend) {
    // Scrooby's native 90-degree 4:3 overlay, including in native 16:9 mode.
    return !depth_test && alpha_blend && std::fabs(cotangent - 1) < 1e-3f && std::fabs(aspect - 4.0f / 3.0f) < 1e-3f;
}

// Hit & Run's 3D view stops a column (two of 720) and a row short of the
// frame (its own window ends at 639/640 across and starts at 0.5/480 up),
// which a TV's overscan hid: a line of the clear's colour down the right side.
// The black round the circle that closes before a mission has a view a row
// short too, but as wide as the frame: under the filled scene it left a line
// of the street along the bottom for the half second the circle takes.
// Such a view, {x, y, width, height}, fills the frame; any other is as given.
inline std::array<uint32_t, 4> filled_view(const std::array<uint32_t, 4>& v, uint32_t width, uint32_t height) {
    if (v[0] == 0 && v[1] == 0 && v[2] <= width && v[2] + 2 >= width && v[3] + 1 == height) return {0, 0, width, height};
    return v;
}

// Whether Hit & Run's radar has its dial, by the pieces drawn a frame earlier
// (the radar's own viewport, `map`, is one of them). The game hides the HUD
// before a film's fade but goes on drawing the map: its roads and houses
// stayed, bare, over the scene and over the black.
inline bool dial_shown(std::span<const Rect> drawn, const Rect& map) {
    return std::ranges::any_of(drawn, [&](const Rect& r) {
        const float w = std::min(r[1], map[1]) - std::max(r[0], map[0]), h = std::min(r[3], map[3]) - std::max(r[2], map[2]);
        return r != map && w > 0 && h > 0 && 2 * w * h > (map[1] - map[0]) * (map[3] - map[2]);
    });
}

// Whether a draw is Hit & Run's fade to or from black: a plain colour blended
// over whatever the depth. It doesn't set the alpha test, and drew with the
// test at one half a coin's glint had left on: for the fifth of a second a
// coin glints, a fade under half dark wasn't there and the scene flashed up
// bright. A fade has nothing to test.
inline bool plain_fade(bool textured, bool alpha_blend, bool depth_always, bool depth_write) {
    return !textured && alpha_blend && depth_always && !depth_write;
}

// Whether a row-major projection is Hit & Run's GUI camera (cotangent 1 at
// 4:3, w from z). Its half-pixel shift has the wrong sign down the screen,
// so all it draws lies one row low: the front end's television frame left
// the top row bare.
inline bool gui_camera(std::span<const float, 16> projection) {
    return projection[11] == 1 && projection[15] == 0 && std::fabs(projection[0] - 1) < 1e-3f && std::fabs(projection[5] - 4.0f / 3.0f) < 1e-3f;
}

// A piece the layout can anchor on: finite, and not a backdrop across most
// of the frame.
inline bool usable(const Rect& r, float width, float height) {
    return std::ranges::all_of(r, [](float v) { return std::isfinite(v); }) &&
           r[1] > r[0] && r[3] > r[2] && r[1] - r[0] < 0.8f * width && r[3] - r[2] < 0.8f * height;
}

// The board a piece is drawn on, or null: of the pieces drawn before it this
// frame (`drawn`, in order), the last one large enough to be a menu's board,
// clear of the frame's sides, that it overlaps. One that hangs over the
// board's side is on it (Quit's traffic light); one drawn before the board is
// under it, whatever they share (the race's timer behind Mission Over).
inline const Rect* board_under(const Rect& piece, std::span<const Rect> drawn, float width, float height) {
    for (std::size_t i = drawn.size(); i-- > 0;) {
        const Rect& b = drawn[i];
        if (usable(b, width, height) && b[1] - b[0] >= 0.3f * width && b[3] - b[2] >= 0.25f * height && b[0] > 0.02f * width &&
            b[1] < 0.98f * width && piece[0] < b[1] && piece[1] > b[0] && piece[2] < b[3] && piece[3] > b[2])
            return &b;
    }
    return nullptr;
}

// A viewport of a piece's own: smaller than half the frame both ways (a race's map).
inline bool inset_view(const Rect& v, float width, float height) {
    return v[1] > v[0] && v[3] > v[2] && 2 * (v[1] - v[0]) < width && 2 * (v[3] - v[2]) < height;
}
// A piece of a race's HUD, not a colour or a picture across the frame (or across a player's half of it).
inline bool race_piece(const Rect& r, float width, float height) {
    if (!std::ranges::all_of(r, [](float v) { return std::isfinite(v); })) return false;
    const bool across = r[1] - r[0] >= 0.9f * width, down = r[3] - r[2] >= 0.45f * height, half = r[1] - r[0] >= 0.45f * width && r[3] - r[2] >= 0.9f * height;
    return !(across && down) && !half;
}

// How two players share the frame: one view above the other, or side by side.
enum class Split { None, Rows, Columns };

// The split a viewport belongs to: exactly one half of the frame, a whole
// side long.
inline Split split_of(const Rect& viewport, float width, float height) {
    const auto half = [](float from, float to, float whole) {
        return std::fabs(to - from - whole / 2) <= 1 && (std::fabs(from) <= 1 || std::fabs(to - whole) <= 1);
    };
    const auto all = [](float from, float to, float whole) { return std::fabs(from) <= 1 && std::fabs(to - whole) <= 1; };
    if (all(viewport[0], viewport[1], width) && half(viewport[2], viewport[3], height)) return Split::Rows;
    if (half(viewport[0], viewport[1], width) && all(viewport[2], viewport[3], height)) return Split::Columns;
    return Split::None;
}

// The view a piece belongs to: the player's half it lies in, or the whole
// frame (one player, or a piece across both halves).
inline Rect player_view(Split split, const Rect& piece, float width, float height) {
    const float slack = 0.01f * height;
    if (split == Split::Rows) {
        if (piece[3] <= height / 2 + slack) return {0, width, 0, height / 2};
        if (piece[2] >= height / 2 - slack) return {0, width, height / 2, height};
    } else if (split == Split::Columns) {
        if (piece[1] <= width / 2 + slack) return {0, width / 2, 0, height};
        if (piece[0] >= width / 2 - slack) return {width / 2, width, 0, height};
    }
    return {0, width, 0, height};
}

// A line too wide to rest in an outer third: a message ("You got the
// passenger!"), whose place is the middle, and which slides in and out of the
// view across the thirds.
inline bool message(float lo, float hi, float width) { return hi - lo >= 0.5f * width; }

// How far a piece moved since the last frame: from the nearest piece of the
// same size at the same height in `before`; 0 for a new one. A digit, a sign
// or a colon (under a tenth of the frame's `height` each way) hasn't moved: the
// clock's or the money's are laid out anew as they change, and one that stood
// elsewhere on the line hasn't slid from there.
inline float slide_of(const Rect& piece, std::span<const Rect> before, float height) {
    if (std::max(piece[1] - piece[0], piece[3] - piece[2]) < 0.1f * height) return 0.0f;
    float moved = INFINITY;
    for (const Rect& r : before)
        if (std::fabs(r[2] - piece[2]) < 0.5f && std::fabs(r[3] - piece[3]) < 0.5f && std::fabs((r[1] - r[0]) - (piece[1] - piece[0])) < 0.5f &&
            std::fabs(piece[0] - r[0]) < std::fabs(moved))
            moved = piece[0] - r[0];
    return std::isfinite(moved) ? moved : 0.0f;
}

// Whether a piece stands where one stood last frame, near enough (the clock's
// hourglass turns, and it pulses).
inline bool stands(const Rect& piece, std::span<const Rect> before, float height) {
    const float near_by = 0.04f * height;  // (twice the middles' distance)
    return std::ranges::any_of(before, [&](const Rect& r) {
        return std::fabs(r[0] + r[1] - piece[0] - piece[1]) < near_by && std::fabs(r[2] + r[3] - piece[2] - piece[3]) < near_by &&
               std::fabs(r[1] - r[0] - piece[1] + piece[0]) < near_by && std::fabs(r[3] - r[2] - piece[3] + piece[2]) < near_by;
    });
}

// Whether a message (`line`) is only passing a digit or a sprite that stands:
// MISSION COMPLETED! drops in past the clock, and for the frame they were level
// made one line of it. `line` was in `before` (the last frame, or the one
// before that) if it stands too.
inline bool passes(const Rect& line, const Rect& piece, std::span<const Rect> last, std::span<const Rect> before, float width, float height) {
    if (!message(line[0], line[1], width) || std::max(piece[1] - piece[0], piece[3] - piece[2]) >= 0.1f * height) return false;
    const bool rests = std::ranges::any_of(before, [&](const Rect& r) {
        return std::ranges::equal(r, line, [](float a, float b) { return std::fabs(a - b) < 0.5f; });
    });
    return !rests && stands(piece, last, height);
}

// Artwork zooming out past the frame (the starting light at GO): taller than
// the frame, which no bar, fade or backdrop is.
inline bool zoomed_past(const Rect& r, float height) { return r[3] - r[2] > 1.25f * height; }

// A picture nearly as wide as its view that goes on past the view's right side
// and starts inside it: GAME OVER's sign on its arm, in place or coming in.
inline bool hangs_from_right(const Rect& r, const Rect& view) {
    const float w = view[1] - view[0];
    return r[1] - r[0] >= 0.9f * w && r[1] > view[1] && r[0] > view[0] + 0.02f * w;
}

// How far a piece from `lo` to `hi` in its view goes with the side it is
// nearest: all the way (1) in the outer quarters, not at all (0) in the middle
// third, and evenly from the one to the other between them. The trip's
// stopwatch and tip, which fly from the middle into the money at a drop-off,
// jumped an eighth of the picture on the way.
// In a view higher than wide (two players side by side) a piece can be too wide
// for its middle to come into the outer quarter: the players' maps stood 5 and
// 32 pixels too far in at 21:9. There one resting by a side is at it too.
inline float side_share(const Rect& view, float lo, float hi) {
    const float width = view[1] - view[0], centre = (lo + hi) * 0.5f - view[0];
    const float share = std::clamp((width / 3 - std::min(centre, width - centre)) / (width / 3 - width / 4), 0.0f, 1.0f);
    if (width >= view[3] - view[2] || message(lo, hi, width)) return share;
    const float gap = std::min(lo - view[0], view[1] - hi) / width;
    return std::max(share, std::clamp((0.2f - gap) / 0.08f, 0.0f, 1.0f));
}

// The x a piece from `lo` to `hi` is squeezed about in its view: the side
// it is near (side_share), else (or for `middle`) the view's middle. A
// message goes from the one to the other as it leaves the view, so it slides
// out without a jump and is gone at the view's side.
inline float squeeze_about(const Rect& view, float lo, float hi, bool middle) {
    const float width = view[1] - view[0], centre = (lo + hi) * 0.5f - view[0];
    if (!middle && message(lo, hi, width)) {
        const float gone = std::max(0.0f, std::max(view[0] - lo, hi - view[1])) / (hi - lo);
        const float side = std::min(gone, 1.0f) * width * 0.5f;
        return view[0] + width * 0.5f + (centre < width * 0.5f ? -side : side);
    }
    const float share = middle ? 0.0f : side_share(view, lo, hi);
    if (share >= 1) return centre < width * 0.5f ? view[0] : view[1];
    return view[0] + width * 0.5f + (centre < width * 0.5f ? -0.5f : 0.5f) * share * width;
}

// A camera's picture in a viewport of its own (lo to hi) that is squeezed by
// `k` about `about`: the camera is widened by 1/k already, so its picture is
// moved with the viewport and not squeezed again. How far it moves.
inline float camera_inset_shift(float lo, float hi, float about, float k) {
    return ((lo + hi) * 0.5f - about) * (k - 1.0f);
}

// Nearby pieces form one rigid group: `group` grown by every piece of the
// layout within 2% of the frame of it, until none is.
inline Rect grown(Rect group, std::span<const Rect> layout, float width, float height) {
    const float gap_x = 0.02f * width, gap_y = 0.02f * height;
    for (bool grew = true; grew;) {
        grew = false;
        for (const Rect& r : layout) {
            if (!usable(r, width, height) || r[0] > group[1] + gap_x || r[1] < group[0] - gap_x ||
                r[2] > group[3] + gap_y || r[3] < group[2] - gap_y) continue;
            const Rect joined = {std::min(group[0], r[0]), std::max(group[1], r[1]),
                                 std::min(group[2], r[2]), std::max(group[3], r[3])};
            if (joined != group) group = joined, grew = true;
        }
    }
    return group;
}

// A line of text is one group too, though the space between its words can be
// wider than `grown` allows (Hit & Run's MISSION COMPLETE! spreads as it
// fades): `group`, if no higher than text, with the pieces on its rows up to
// one and a half of its heights away.
inline Rect text_line(Rect group, std::span<const Rect> layout, float width, float height) {
    const auto high = [](const Rect& r) { return r[3] - r[2]; };
    for (bool grew = true; grew;) {
        grew = false;
        if (high(group) > 0.12f * height) return group;
        const float gap = 1.5f * high(group);
        for (const Rect& r : layout) {
            const float shared = std::min(group[3], r[3]) - std::max(group[2], r[2]), tallest = std::max(high(group), high(r));
            if (!usable(r, width, height) || high(r) > 0.12f * height || shared < 0.5f * tallest ||
                r[0] > group[1] + gap || r[1] < group[0] - gap) continue;
            const Rect joined = {std::min(group[0], r[0]), std::max(group[1], r[1]),
                                 std::min(group[2], r[2]), std::max(group[3], r[3])};
            if (joined != group) group = joined, grew = true;
        }
    }
    return group;
}

// Keep the original outer edge of each HUD group at its native screen
// coordinate while preserving the artwork's aspect ratio.
inline Offset native_margin_offset(const Rect& group, float width, float height, float squeeze) {
    if (!usable(group, width, height)) return {};
    const float centre = (group[0] + group[1]) * 0.5f;
    if (centre >= width / 3 && centre <= width * 2 / 3) return {};
    const float edge = group[centre < width / 3 ? 0 : 1];
    return {(edge - width * 0.5f) * (1.0f - squeeze), 0};
}

// The board of a mission's card, a plain panel of a size of its own. It is the
// first piece of the card's page drawn, at rest in the middle or sliding.
inline bool mission_card(const Rect& r, float width, float height) {
    return std::fabs(r[1] - r[0] - 0.604f * width) < 0.01f * width && std::fabs(r[2] - 0.117f * height) < 0.01f * height &&
           std::fabs(r[3] - 0.917f * height) < 0.01f * height;
}

// How far across a piece of that page goes on a wider picture, squeezed about
// the middle by `squeeze`. An arm pushes the card in from the left and lets
// go, and one from the right pulls it away; each came and went at the native
// screen's sides, an eighth of the picture short of them at 21:9. So what
// slides goes to the wide picture's side by the time the game has it off its
// own: the card with the arm that holds it, or an arm by itself. `card_before`
// and `before` are the last frame's card and pieces: an arm is drawn in tiles,
// and all of them go by the end of it that takes hold of the card.
inline float mission_card_offset(const Rect& r, const Rect& card, const std::optional<Rect>& card_before, std::span<const Rect> before,
                                 float width, float height, float squeeze) {
    const float full = (1.0f - squeeze) * width * 0.5f, middle = (card[0] + card[1]) * 0.5f;
    const auto slid = [&](const Rect& c) {  // from rest, 0, to off the screen on one side or the other
        const float from = (c[0] + c[1] - width) * 0.5f;
        return std::fabs(from) < 0.005f * width ? 0.0f : std::clamp(from / ((width + c[1] - c[0]) * 0.5f), -1.0f, 1.0f);
    };
    if (const float share = slid(card); share != 0.0f) return share * full;
    if (!card_before || slid(*card_before) != 0.0f) return 0.0f;
    const bool left = (r[0] + r[1]) * 0.5f < middle;
    const auto beside = [&](const Rect& p) {  // past the card and its border
        return p[1] > p[0] && p[3] - p[2] < 0.5f * height && (left ? p[0] < card[0] - 0.028f * width : p[1] > card[1] + 0.055f * width);
    };
    const auto level = [](const Rect& a, const Rect& b) { return std::fabs(a[2] - b[2]) < 0.5f && std::fabs(a[3] - b[3]) < 0.5f; };
    const auto arm = [&](const Rect& p) {  // beside the card, or level with a tile that is
        return beside(p) || std::ranges::any_of(before, [&](const Rect& q) { return level(p, q) && ((q[0] + q[1]) * 0.5f < middle) == left && beside(q); });
    };
    if (!arm(r)) return 0.0f;
    float end = left ? -INFINITY : INFINITY;
    for (const Rect& p : before)
        if (((p[0] + p[1]) * 0.5f < middle) == left && arm(p)) end = left ? std::max(end, p[1]) : std::min(end, p[0]);
    if (!std::isfinite(end)) end = left ? r[1] : r[0];  // its first frame
    // Where the arm takes hold: over the card's edge.
    const float hold = left ? card[0] + 0.047f * width : card[1] - 0.015f * width;
    return left ? -full * std::clamp((hold - end) / hold, 0.0f, 1.0f) : full * std::clamp((end - hold) / (width - hold), 0.0f, 1.0f);
}

// Hit & Run's mission corner: the objective's icon at the top left, and right
// of it the count, the clock or the bar, which come and go. The icon also
// stands on the message's box at the bottom, in the middle of a wide picture,
// and flies up from there.
inline Rect mission_corner(float width, float height) { return {0.17f * width, 0.43f * width, 0.08f * height, 0.28f * height}; }

// How much of that corner's offset a piece of it takes: all of it at the top,
// none on the message's box, and in between for the icon on its way (from half
// way down, below the words that can stand under it). Below 0
// for a piece of anything else. `group` is the piece's own group, `before` the
// last frame's pieces. The pieces were grouped by what stood near them, and
// the count and the clock jumped as the icon flew past.
inline float mission_corner_share(const Rect& r, const Rect& group, std::span<const Rect> before, float width, float height) {
    if (r[0] < 0.14f * width || group[1] > 0.6f * width) return -1.0f;  // (a line across the middle, the box)
    if (r[1] <= 0.45f * width && r[3] <= 0.5f * height) return 1.0f;
    const auto icon = [&](const Rect& p) { return usable(p, width, height) && p[0] >= 0.14f * width && p[1] <= 0.285f * width; };
    if (!icon(r)) return -1.0f;
    // The icon is drawn in tiles: all go by the middle of the whole.
    const float gap = 0.02f * height;
    float top = r[2], bottom = r[3];
    bool found = false;
    for (const Rect& p : before) {
        if (!icon(p) || p[2] > r[3] + 0.2f * height || p[3] < r[2] - 0.2f * height) continue;
        if (!found) top = p[2], bottom = p[3], found = true;
        else if (p[2] <= bottom + gap && p[3] >= top - gap) top = std::min(top, p[2]), bottom = std::max(bottom, p[3]);
    }
    return std::clamp((0.72f - 0.5f * (top + bottom) / height) / (0.72f - 0.5f), 0.0f, 1.0f);
}

// The two Scrooby letterbox polygons span the native screen and slide in
// from outside it. Include the sliver left by their off-screen position.
inline bool cinematic_bar_extent(const Rect& r, float width, float height) {
    if (!(std::fabs(r[0]) < 0.03f * width && std::fabs(r[1] - width) < 0.03f * width)) return false;
    return (r[2] <= 1.0f && r[3] < height * 0.25f) ||
           (r[2] > height * 0.75f && r[3] >= height - 1.0f);
}

// Whether a piece reaches from side to side of the frame: a fade, half of the
// curtain that closes behind a mission's card (the letterbox bars, grown
// until they meet), or one of the three bands that dim the bonus game's page.
// It hides whatever is there, so it must cover a wider picture too. (A pixel
// short counts: the game's frame ends there.)
inline bool covers_frame(const Rect& r, float width) {
    const float x = 0.004f * width;
    return r[0] <= x && r[1] >= width - x && r[3] > r[2];
}

// An end of a plain backdrop drawn in pieces side by side, from the frame's top
// to its bottom and past one side of it only: the page a phone booth opens is
// a middle and two such ends. The middle is squeezed about the frame's centre
// with the rest of the page (by `squeeze`); an end keeps against it and still
// reaches the wider picture's side. The end's own {scale, centre} across, or a
// scale of 0 for any other piece.
inline std::array<float, 2> backdrop_end(const Rect& r, float width, float height, float squeeze) {
    const float x = 0.004f * width, y = 0.004f * height, middle = 0.5f * width;
    const bool left = r[0] <= x && r[1] > x && r[1] < middle, right = r[1] >= width - x && r[0] < width - x && r[0] > middle;
    if (left == right || r[2] > y || r[3] < height - y) return {0, 0};
    const float inner = left ? r[1] : r[0], outer = left ? r[0] : r[1];
    const float inner_to = middle + squeeze * (inner - middle), outer_to = left ? -2.0f : width + 2.0f;
    const float scale = (outer_to - inner_to) / (outer - inner);
    if (std::fabs(scale - 1) < 1e-4f) return {0, 0};
    return {scale, (inner_to - scale * inner) / (1 - scale)};
}

// A picture from the frame's top to its bottom that leaves its sides bare (a
// film on a wide screen), drawn `squeeze` as wide about the middle: where its
// left and right edges are then. False for anything else.
inline bool bare_sides(const Rect& r, float width, float height, float squeeze, float* left, float* right) {
    const float middle = 0.5f * width;
    *left = middle + (r[0] - middle) * squeeze, *right = middle + (r[1] - middle) * squeeze;
    return r[2] <= 0.004f * height && r[3] >= 0.996f * height && r[1] - r[0] >= 0.5f * width && (*left >= 1.0f || *right <= width - 1.0f);
}

// Road Rage's front end draws its sky over the frame but for two rows at the
// top, two columns at the right, and all below y 381, where the console's
// picture has its set: a wider one looks past the set's sides, at the clear's
// colour. The sky's own {scale, centre} across that takes it past both sides,
// or a scale of 0 for any other piece.
inline std::array<float, 2> short_sky(const Rect& r, float width, float height) {
    const float x = 0.01f * width, y = 0.01f * height;
    if (!(r[0] <= 0 && r[0] > -x && r[1] > width - x && r[1] < width + x && r[2] > -y && r[2] < y && r[3] > 0.7f * height && r[3] < height - y))
        return {0, 0};
    const float scale = (width + 4) / (r[1] - r[0]);
    return {scale, (-2 - r[0] * scale) / (1 - scale)};
}

// Road Rage's plain pages and fades, over the whole frame but a row lower: how
// far down they start, or 0 for any other piece.
inline float row_low(const Rect& r, float width, float height) {
    return covers_frame(r, width) && r[2] > 0.5f && r[2] <= 0.005f * height && r[3] >= height ? r[2] : 0.0f;
}

// The upper of the two black bars of the E3 2001 demo's opening scene, across
// the frame but a row low: how far. A line of the scene showed above it.
inline float upper_scene_bar_low(const Rect& r, float width, float height) {
    return covers_frame(r, width) && r[2] > 0.5f && r[2] <= 0.005f * height && r[3] < 0.4f * height ? r[2] : 0.0f;
}

// The lorry the options are listed on, one picture of 415x375 that ends past
// the 4:3 frame's right side: a wider picture showed it cut off there. Its
// ribs repeat every 27, and right of its wheel and clamps every stretch of 135
// is like the next, so it goes on by copies of itself, each 135 on and only
// the part past the one before. How many reach the wider picture's side when
// the frame is squeezed by `squeeze` about its middle.
inline constexpr float kLorryStretch = 135;
inline uint32_t lorry_copies(const Rect& r, float width, float height, float squeeze) {
    const float s = height / 480, side = 0.5f * width + 0.5f * width / squeeze;
    if (std::fabs(r[1] - r[0] - 415 * s) > 2 * s || std::fabs(r[2] - 105 * s) > 2 * s || std::fabs(r[3] - 480 * s) > 2 * s || r[1] >= side) return 0;
    return uint32_t(std::ceil((side - r[1]) / (kLorryStretch * s)));
}

// It drives in from just past the 4:3 frame's side, where a wider picture saw
// it appear out of nothing. How much farther right it, or the door on its back,
// is to be on the way, so as to come from past the wider side; 0 where it stops.
inline float lorry_slide(const Rect& r, float width, float height, float squeeze) {
    const float s = height / 480, side = 0.5f * width + 0.5f * width / squeeze;
    const auto is = [&](float wide, float top, float bottom) {
        return std::fabs(r[1] - r[0] - wide * s) < 2 * s && std::fabs(r[2] - top * s) < 2 * s && std::fabs(r[3] - bottom * s) < 2 * s;
    };
    const float rest = is(415, 105, 480) ? 265 * s : is(11, 108, 355) ? 270 * s : INFINITY;
    return r[0] > rest + s ? (r[0] - rest) * (side - width) / (width - 265 * s) : 0.0f;
}

// The ten clouds of the front end's sky, each at a height of its own, drift
// across the 4:3 frame, and once out of it begin again at the other side: in
// a wider picture they vanished and appeared in the open sky. How far a cloud
// goes before it begins again (the frame and its own width), or 0 for any
// other piece: drawn at every such distance as well, it is always on its way.
inline float cloud_round(const Rect& r, float width, float height) {
    static constexpr std::array<std::array<float, 3>, 10> clouds = {{{139, 97, 124}, {131, 140, 182}, {180, 210, 254}, {84, 155, 182}, {54, 125, 142},
                                                                    {227, 152, 203}, {143, 100, 141}, {285, -1, 45}, {322, 16, 81}, {337, 61, 130}}};
    const float s = height / 480;
    return std::ranges::any_of(clouds, [&](const auto& c) {
        return std::fabs(r[1] - r[0] - c[0] * s) < 2 * s && std::fabs(r[2] - c[1] * s) < 2 * s && std::fabs(r[3] - c[2] * s) < 2 * s;
    }) ? width + r[1] - r[0] : 0.0f;
}

// Whether a piece is a tile of artwork as large as the frame, as the game's
// tools cut it: 254, 254, 126 and 30 units across and 254, 126, 62, 30 and 30
// down, from the top-left corner, in its 640x480. The front end's television
// frame is; the game stretches it with the picture (its 16:9), so a wider
// picture does too, or the room shows on both sides of the set.
inline bool full_frame_tile(const Rect& r, float width, float height) {
    static constexpr std::array<std::array<float, 2>, 4> across = {{{0, 254}, {254, 254}, {508, 126}, {634, 30}}};
    static constexpr std::array<std::array<float, 2>, 5> down = {{{0, 254}, {254, 126}, {380, 62}, {442, 30}, {472, 30}}};
    const auto one = [](const auto& cuts, float from, float to, float scale) {
        return std::ranges::any_of(cuts, [&](const auto& c) {
            return std::fabs(from / scale - c[0]) < 1.5f && std::fabs((to - from) / scale - c[1]) < 0.75f;
        });
    };
    return one(across, r[0], r[1], width / 640) && one(down, r[2], r[3], height / 480);
}

// A letterbox bar slid away: the game parks it a row short of off-screen,
// which leaves a black line along the picture's edge.
inline bool cinematic_bar_away(const Rect& r, float width, float height) {
    return cinematic_bar_extent(r, width, height) && (r[3] <= 2.0f || r[2] >= height - 2.0f);
}

// Nearby pieces form one rigid group. Native inset viewports are included in
// the layout so the minimap, its frame, icons and clipping share an anchor.
inline Offset corner_inset(Rect group, std::span<const Rect> layout, float width, float height,
                           float squeeze, unsigned inset_x, unsigned inset_y) {
    if (!(width > 0 && height > 0 && squeeze > 0) || !usable(group, width, height)) return {};
    group = grown(group, layout, width, height);
    const float centre_x = (group[0] + group[1]) * 0.5f, centre_y = (group[2] + group[3]) * 0.5f;
    const bool left = centre_x < width / 3, right = centre_x > width * 2 / 3;
    const bool top = centre_y < height / 3, bottom = centre_y > height * 2 / 3;
    if ((!left && !right) || (!top && !bottom)) return {};  // central messages stay centred
    const float margin_x = std::max(2.0f, width * float(std::min(inset_x, 25u)) / 100);
    const float margin_y = std::max(2.0f, height * float(std::min(inset_y, 25u)) / 100);
    const auto screen_x = [&](float x) { return width * 0.5f + (x - width * 0.5f) * squeeze; };
    return {left ? margin_x - screen_x(group[0]) : width - margin_x - screen_x(group[1]),
            top ? margin_y - group[2] : height - margin_y - group[3]};
}

// The corners' outer edges held steady while a piece at one pulses: the edge
// is the outermost of the last 128 to 256 frames (the caller's count: the
// display's sixtieths of a second, so a faster frame rate holds no less long). (The clock beside the timer
// swells and shrinks by 1.6% of the frame, and took the timer with it.) Groups
// further apart than that, or one that moves, each keep their own.
//
// When a piece comes to a corner that has stood, or leaves it (a head-to-head's
// flag beside its holder's money), the corner glides to its new edge in a fifth
// of a second: the money jumped there.
class SteadyEdges {
public:
    // The edge `x`, `y` of a group in the corner `left`, `top`, seen in `frame`.
    Offset hold(bool left, bool top, float x, float y, uint64_t frame, float width, float height) {
        const uint64_t span = frame / 128;
        std::erase_if(held_, [&](const Held& h) { return h.span + 1 < span || h.span > span; });
        const auto outer = [&](Offset a, Offset b) {
            return Offset{left ? std::min(a.x, b.x) : std::max(a.x, b.x), top ? std::min(a.y, b.y) : std::max(a.y, b.y)};
        };
        const Offset seen{x, y};
        Held* held = nullptr;
        for (Held& h : held_) {
            const Offset edge = outer(h.before, h.now);
            if (h.left != left || h.top != top || std::fabs(edge.x - x) > 0.03f * width || std::fabs(edge.y - y) > 0.02f * height) continue;
            held = &h;
            break;
        }
        const bool back = !held || held->seen + kGone < frame;
        // Where the corner has stood until now, if it has: this group's edge without (or with) the piece.
        const Held* stood = nullptr;
        float nearest = INFINITY;
        if (back)
            for (const Held& h : held_) {
                const Offset edge = outer(h.before, h.now);
                const float across = std::fabs(edge.x - x) / width, down = std::fabs(edge.y - y) / height;
                if (&h == held || h.left != left || h.top != top || h.seen + kGone < frame || h.born + kStood > frame || across > 0.08f || down > 0.1f ||
                    across + down >= nearest) continue;
                stood = &h, nearest = across + down;
            }
        const Offset from = stood ? shown(*stood, outer(stood->before, stood->now), frame) : seen;
        const uint64_t born = stood ? stood->born : frame, since = stood ? frame : kNoGlide;
        if (!held) held_.push_back({left, top, span, seen, seen, from, born, since, frame}), held = &held_.back();
        else if (back) held->from = from, held->born = born, held->since = since;
        if (held->span != span) held->before = held->now, held->now = seen, held->span = span;
        held->now = outer(held->now, seen);
        held->seen = frame;
        return shown(*held, outer(held->before, held->now), frame);
    }

private:
    static constexpr uint64_t kGone = 4, kStood = 30, kGlide = 12, kNoGlide = ~uint64_t{0};
    struct Held {
        bool left, top;
        uint64_t span;       // the 128 frames `now` is of
        Offset before, now;  // the outermost edge in the span before, and in this one
        Offset from;         // the edge it glides from, since the frame `since`
        uint64_t born, since, seen;  // `born`: since when the corner has stood; `seen`: the last frame that asked
    };
    static Offset shown(const Held& h, Offset edge, uint64_t frame) {
        if (h.since == kNoGlide || frame >= h.since + kGlide) return edge;
        const float t = frame > h.since ? float(frame - h.since) / float(kGlide) : 0.0f, share = t * t * (3 - 2 * t);
        return {h.from.x + (edge.x - h.from.x) * share, h.from.y + (edge.y - h.from.y) * share};
    }
    std::vector<Held> held_;
};

// A picture in a frame of thin strips, with its caption under it (Road Rage's
// destination, which slides in below the race's HUD), taken out of a layout:
// `picture` gets its pieces, `hud` all the others.
inline void split_framed_pictures(std::span<const Rect> layout, float height, std::vector<Rect>* hud, std::vector<Rect>* picture) {
    hud->clear(), picture->clear();
    const float thin = 0.01f * height, touch = 0.0075f * height;
    std::vector<Rect> panels;
    for (const Rect& r : layout) {
        if (r[1] - r[0] < 0.15f * height || r[3] - r[2] < 0.15f * height) continue;
        // The four strips along its sides: as long as the side, and on it.
        std::array<bool, 4> found{};
        Rect panel = r;
        for (const Rect& s : layout) {
            const bool upright = s[1] - s[0] <= thin && s[2] <= r[2] + touch && s[3] >= r[3] - touch && s[2] >= r[2] - 2 * touch && s[3] <= r[3] + 2 * touch;
            const bool level = s[3] - s[2] <= thin && s[0] <= r[0] + touch && s[1] >= r[1] - touch && s[0] >= r[0] - 2 * touch && s[1] <= r[1] + 2 * touch;
            const std::array<bool, 4> side = {upright && std::fabs(s[1] - r[0]) <= touch, upright && std::fabs(s[0] - r[1]) <= touch,
                                              level && std::fabs(s[3] - r[2]) <= touch, level && std::fabs(s[2] - r[3]) <= touch};
            for (std::size_t i = 0; i < 4; ++i)
                if (side[i]) found[i] = true, panel = {std::min(panel[0], s[0]), std::max(panel[1], s[1]), std::min(panel[2], s[2]), std::max(panel[3], s[3])};
        }
        if (std::ranges::all_of(found, [](bool f) { return f; })) panels.push_back(panel);
    }
    for (const Rect& r : layout) {
        const bool in = std::ranges::any_of(panels, [&](const Rect& p) {
            const float middle = (r[0] + r[1]) * 0.5f;
            const bool on = r[0] >= p[0] - 1 && r[1] <= p[1] + 1 && r[2] >= p[2] - 1 && r[3] <= p[3] + 1;
            const bool caption = middle > p[0] && middle < p[1] && r[2] >= p[3] - 1 && r[2] <= p[3] + 0.04f * height && r[3] - r[2] < 0.06f * height;
            return on || caption;
        });
        (in ? picture : hud)->push_back(r);
    }
}

// The layout a piece is placed with: the framed picture's pieces for one of
// them (a piece as large and as high as one had last frame, wherever the
// slide has brought it), else the HUD's.
inline std::span<const Rect> layout_of(const Rect& piece, std::span<const Rect> hud, std::span<const Rect> picture) {
    const auto same = [&](const Rect& r) {
        return std::fabs(r[2] - piece[2]) < 1 && std::fabs(r[3] - piece[3]) < 1 && std::fabs((r[1] - r[0]) - (piece[1] - piece[0])) < 1;
    };
    const bool in_picture = std::ranges::any_of(picture, same) && std::ranges::none_of(hud, same);
    return in_picture ? picture : hud;
}

// The HUD setting's "custom" placement for a game whose 2D is squeezed back
// to its shape about the screen's edges (the HUD at the edges, d3d.cpp): a
// piece in the left or right third of the frame moves with its corner (every
// piece on the same side within 10% of the frame's height of it, as a timer
// and the score under it, or a column of button prompts), squeezed by
// `squeeze` about its own side of the screen (`about`: 0 or `width`) and
// moved so that the corner sits `inset_x` and `inset_y` percent of the frame
// (0-25) from its edges (0: against them). `offset` is in the frame's pixels
// after the squeeze. Nothing for a piece in the middle third across, or a
// corner whose middle is in the middle third down: messages, and pieces
// halfway down a side, keep their place. The race's map (`map`) is always in
// a corner, the nearer one: the second player's, at the first player's place
// in the whole frame, is just above the bottom third of that player's view.
struct Placement {
    float about = 0;
    Offset offset;
};
inline bool corner_placement(Rect group, std::span<const Rect> layout, float width, float height, float squeeze,
                             unsigned inset_x, unsigned inset_y, Placement* out, SteadyEdges* steady = nullptr, uint64_t frame = 0, bool map = false) {
    if (!(width > 0 && height > 0 && squeeze > 0) || !usable(group, width, height)) return false;
    const float centre_x = (group[0] + group[1]) * 0.5f;
    const bool left = centre_x < width / 3, right = centre_x > width * 2 / 3;
    if ((!left && !right) || message(group[0], group[1], width)) return false;
    const auto same_side = [&](const Rect& r) {
        const float x = (r[0] + r[1]) * 0.5f;
        return (left ? x < width / 3 : x > width * 2 / 3) && !message(r[0], r[1], width);  // (one sliding past took the corner with it)
    };
    const float gap_y = 0.1f * height;
    for (bool grew = true; grew;) {
        grew = false;
        for (const Rect& r : layout) {
            // (The destination's picture waits off the screen for the whole of a trip.)
            if (r[1] <= 0 || r[0] >= width || r[3] <= 0 || r[2] >= height) continue;
            if (!usable(r, width, height) || !same_side(r) || r[2] > group[3] + gap_y || r[3] < group[2] - gap_y) continue;
            const Rect joined = {std::min(group[0], r[0]), std::max(group[1], r[1]), std::min(group[2], r[2]), std::max(group[3], r[3])};
            if (joined != group) group = joined, grew = true;
        }
    }
    // Past the side: it is sliding in or out (the destination's picture and
    // its caption), and the corner would pull it in from off the screen.
    if (left ? group[0] < -1 : group[1] > width + 1) return false;
    const float centre_y = (group[2] + group[3]) * 0.5f;
    const bool top = centre_y < height / (map ? 2.0f : 3.0f), bottom = map ? !top : centre_y > height * 2 / 3;
    if (!top && !bottom) return false;
    const float margin_x = std::max(2.0f, width * float(std::min(inset_x, 25u)) / 100);
    const float margin_y = std::max(2.0f, height * float(std::min(inset_y, 25u)) / 100);
    out->about = left ? 0.0f : width;
    Offset edge{group[left ? 0 : 1], group[top ? 2 : 3]};
    if (steady) edge = steady->hold(left, top, edge.x, edge.y, frame, width, height);
    const float side = out->about + (edge.x - out->about) * squeeze;  // on screen
    out->offset = {left ? margin_x - side : width - margin_x - side, (top ? margin_y : height - margin_y) - edge.y};
    return true;
}

// corner_placement within a player's view: `group` and the layout's pieces
// that lie in it (across, their middles: one may be sliding past its side)
// are placed as if the view were the frame.
inline bool corner_placement_in(const Rect& view, const Rect& group, std::span<const Rect> layout, float squeeze, unsigned inset_x,
                                unsigned inset_y, Placement* out, SteadyEdges* steady = nullptr, uint64_t frame = 0, bool map = false) {
    const auto within = [&](const Rect& r) { return Rect{r[0] - view[0], r[1] - view[0], r[2] - view[2], r[3] - view[2]}; };
    const float width = view[1] - view[0], height = view[3] - view[2], slack = 0.02f * height;
    std::vector<Rect> local;
    local.reserve(layout.size());
    for (const Rect& r : layout)
        if (const float middle = (r[0] + r[1]) * 0.5f; middle >= view[0] && middle <= view[1] && r[2] >= view[2] - slack && r[3] <= view[3] + slack) local.push_back(within(r));
    if (!corner_placement(within(group), local, width, height, squeeze, inset_x, inset_y, out, steady, frame, map)) return false;
    out->about += view[0];
    return true;
}

}  // namespace qilin::host::hud
