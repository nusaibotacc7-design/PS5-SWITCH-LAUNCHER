#include "../source/cover_window.hpp"
#include <cassert>
#include <numeric>
struct Card { bool coverChecked = false; unsigned coverFrame = 0; int blur = 0; };
int main() {
    std::vector<Card> items(1000);
    std::vector<int> view(items.size());
    std::iota(view.begin(),view.end(),0);
    unsigned frame = 0;
    int loads = 0, live = 0, current = 1, previous = 2;
    auto step = [&](int sel, bool grid, bool allow = true) {
        int before = loads;
        covers::update(items,view,sel,grid,current,previous,++frame,allow,
            [&](Card& c) {
                assert(c.blur != current && c.blur != previous);
                c.blur = 0;
                --live;
            }, [&](Card& c) {
                assert(!c.coverChecked);
                int id = int(&c-items.data()) + 1;
                c.blur = id == 7 ? 0 : id;
                ++loads;
                ++live;
                assert(live <= 20);
            });
        assert(loads-before <= (allow ? 1 : 0));
    };
    step(-1,true);
    step(0,true,false);
    assert(!loads);
    for(int i=0;i<60;i++) step(0,true);
    assert(loads==18 && items[6].coverChecked);
    for(int i=0;i<1000;i++) {
        step(i,false);
        assert(items[i].coverChecked);
    }
    assert(items[0].blur==1 && items[1].blur==2);
    for(int i=999;i>=0;i-=18) {
        for(int j=0;j<20;j++) step(i,true);
        for(int j=i/18*18;j<std::min(1000,i/18*18+18);j++) assert(items[j].coverChecked);
    }
    view={5,5,701};
    for(int j=0;j<5;j++) step(2,false);
    assert(items[5].coverChecked && items[701].coverChecked);
    view.clear();
    step(0,false);
}
