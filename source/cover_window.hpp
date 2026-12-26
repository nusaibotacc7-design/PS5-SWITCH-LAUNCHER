#pragma once
#include <algorithm>
#include <vector>

namespace covers {
// Use indices, not pointers into the vector. A title can appear twice in Recents.
// The grid has 18 slots. Keep two trailing neighbours in carousel mode.
template<class Items, class Texture, class Drop, class Load>
void update(Items& items, const std::vector<int>& view, int selected, bool grid,
            Texture current, Texture previous, unsigned frame, bool canLoad,
            Drop drop, Load load) {
    const int n = static_cast<int>(view.size());
    if (selected < 0 || selected >= n) return;
    const int first = grid ? selected / 18 * 18 : std::max(0, selected - 2);
    const int end = std::min(n, grid ? first + 18 : selected + 13);
    int next = -1;
    auto mark = [&](int pos) {
        auto& item = items[view[pos]];
        item.coverFrame = frame;
        // Capa que falhou (ex.: faltou memoria) ganha nova tentativa a cada ~5 s.
        if (item.coverChecked && !item.icon && frame % 300 == 0) item.coverChecked = false;
        if (!item.coverChecked && next < 0) next = view[pos];
    };
    mark(selected);
    for (int i = first; i < end; ++i) mark(i);
    // Before allocating a replacement, discard only textures outside the
    // window. Both ends of an in-progress fade may still reference a blur.
    if (next < 0 || !canLoad) return;
    for (auto& item : items) {
        if (!item.coverChecked || item.coverFrame == frame) continue;
        if (item.blur && (item.blur == current || item.blur == previous)) continue;
        drop(item);
        item.coverChecked = false;
    }
    auto& item = items[next];
    load(item);
    item.coverChecked = true;  // Missing covers must not hit the SD every frame.
}
}
