#include "swiss_table.hpp"
#include <array>
#include <bitset>
#include <iomanip>
#include <iostream>

// 保留独立符号，方便 objdump 单独展示这两个函数的机器码。
extern "C" swiss::Mask scalar_mask(const swiss::Byte* ctrl, swiss::Byte h2) {
    return swiss::Scalar::match(ctrl, h2);
}
#if SWISS_HAS_SSE2
extern "C" swiss::Mask simd_mask(const swiss::Byte* ctrl, swiss::Byte h2) {
    return swiss::Sse2::match(ctrl, h2);
}
#endif

int main() {
    std::array<swiss::Byte, 16> ctrl;
    ctrl.fill(swiss::empty);
    ctrl[2] = ctrl[7] = ctrl[13] = 0x2a;
    ctrl[4] = swiss::deleted;
    std::array<swiss::Word, 16> keys{};
    keys[2] = 42; keys[7] = 170; keys[13] = 298; // 示例指纹为 key 的低 7 位
    const swiss::Word wanted = 298;
    auto mask = scalar_mask(ctrl.data(), wanted & 0x7f);
#if SWISS_HAS_SSE2
    if (simd_mask(ctrl.data(), wanted & 0x7f) != mask) return 1;
#endif
    std::cout << "H2=0x2a  mask=0x" << std::hex << mask << std::dec
              << "  bits[15..0]=" << std::bitset<16>(mask) << '\n';
    while (mask) {
        const auto i = std::countr_zero(mask);
        std::cout << "lane " << i << ": key=" << keys[i]
                  << (keys[i] == wanted ? " -> match\n" : " -> fingerprint collision\n");
        if (keys[i] == wanted) return 0;
        mask &= static_cast<swiss::Mask>(mask - 1);
    }
    return 1;
}
