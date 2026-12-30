#include "check.hpp"
#include "../labs/text_board.hpp"

// No installed fonts, locale or pixel hash are assumed. Compare repetitions
// made in the same process and verify that cached handles are still owned.
int main() {
    using Board=lab::TextBoard<300,102>;
    std::vector<std::uint32_t> expected;
    for (int pass=0;pass<4;++pass) {
        Board b;
        for (int frame=0;frame<48;++frame) {
            b.fill(0,0,300,102,0x112233);
            b.label(9,10,L"双岸    100,000",0xffeedd,16,true);
            b.label(9,40,L"双岸    100,000",0xffeedd,16,true);
            b.label(9,70,L"Meridian    310",0xfed789,13);
            b.finish();
            CHECK(b.fonts.size()==2);
            for (const auto& pair:b.fonts) CHECK(GetObjectType(pair.second)==OBJ_FONT);
            const auto bg=meridian::pixels::rgba(0x112233);
            unsigned contrast=0;
            for (int i=0;i<30*300;++i) {
                CHECK(b.bits[300*10+i]==b.bits[300*40+i]);
                contrast+=b.bits[300*10+i]!=bg;
            }
            CHECK(contrast>60);
            if (expected.empty()) expected.assign(b.bits,b.bits+300*102);
            else CHECK(std::equal(expected.begin(),expected.end(),b.bits));
        }
    }
}
