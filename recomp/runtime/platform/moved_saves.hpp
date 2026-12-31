// A game whose saves were kept in another game's data folder, given its own.
// Hit & Run's USA release shared the PAL one's (qilin/hit-and-run), where
// neither the launcher's saves backup nor a frontend's looked for them.
//
// Runtime code: no std::format.
#pragma once

#include <filesystem>
#include <string>

namespace qilin::platform {

// Once, at the game's first start with a folder of its own (also where there
// is nothing in `from`, whose saves made later are the other game's): the saves in
// `from` copied to `to`, with their history of earlier versions and their
// dates, and the player's settings if `to` has none (or a frontend's few). `from`
// is left as it is: the other game may use it. A save in both keeps the later of
// the two: the one whose history has the other in it, else the newer by its
// date; an older one in `to` goes to its folder saves-before, never lost.
//
// False if a save, or the note that it was done, couldn't be written: `to` is then as it was, and the game
// goes on with `from`. *said: what was done or why not, for the log.
bool bring_saves(const std::filesystem::path& from, const std::filesystem::path& to, std::string* said);

// Whether that was done already (or there was nothing to bring).
bool saves_brought(const std::filesystem::path& to);

}  // namespace qilin::platform
