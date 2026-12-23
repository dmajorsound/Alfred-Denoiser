// The dmajorsound mark, for the corner of the window: two small bitmaps, for 1x and for 2x screens.

#pragma once

namespace DmajorsoundLogo
{
    // One string per pixel row, one hex digit per
    // pixel: its coverage from 0 (empty) to f (full), so the edges stay smooth.
    // clang-format off
    inline constexpr const char* kSmall[] = {
        "0000007ffffeefffffdfd810",
        "0000008ffff84ffffc1fffe3",
        "0000008ffff84ffffb0ffffc",
        "0000008ffff84ffffb0fffff",
        "0000008ffff84ffffb0fffff",
        "0000008ffff84ffffb0fffff",
        "0000008ffff84ffffb0fffff",
        "0000008ffff8199996089998",
        "0015818ffff8000000000000",
        "05eff48ffff8000000000000",
        "4ffff48ffff8000000000000",
        "affff48ffff8000000000000",
        "bffff48ffff8000000000000",
        "9ffff48ffff8000000000000",
        "1cfff48ffff8000000000000",
        "017cfeeffff7000000000000" };
    inline constexpr const char* kLarge[] = {
        "0000000000000bfffffffffffffffffffffffffec8400000",
        "0000000000001ffffffffffdbfffffffffffbdfffffd6000",
        "0000000000001ffffffffff209fffffffff902fffffffb10",
        "0000000000001ffffffffff108fffffffff800ffffffffb0",
        "0000000000001ffffffffff108fffffffff800fffffffff6",
        "0000000000001ffffffffff108fffffffff800fffffffffc",
        "0000000000001ffffffffff108fffffffff800ffffffffff",
        "0000000000001ffffffffff108fffffffff800ffffffffff",
        "0000000000001ffffffffff108fffffffff800ffffffffff",
        "0000000000001ffffffffff108fffffffff800ffffffffff",
        "0000000000001ffffffffff108fffffffff800ffffffffff",
        "0000000000001ffffffffff108fffffffff800ffffffffff",
        "0000000000001ffffffffff108fffffffff800ffffffffff",
        "0000000000001ffffffffff108fffffffff800ffffffffff",
        "0000000000001ffffffffff106fffffffff700cffffffffd",
        "0000000000001ffffffffff1002333333330001333333331",
        "0000000001001ffffffffff1000000000000000000000000",
        "0000038cff501ffffffffff1000000000000000000000000",
        "0002bfffff801ffffffffff1000000000000000000000000",
        "005effffff801ffffffffff1000000000000000000000000",
        "04ffffffff801ffffffffff1000000000000000000000000",
        "0dffffffff801ffffffffff1000000000000000000000000",
        "4fffffffff801ffffffffff1000000000000000000000000",
        "7fffffffff801ffffffffff1000000000000000000000000",
        "8fffffffff801ffffffffff1000000000000000000000000",
        "7fffffffff801ffffffffff1000000000000000000000000",
        "5fffffffff801ffffffffff1000000000000000000000000",
        "1effffffff801ffffffffff1000000000000000000000000",
        "05ffffffff801ffffffffff1000000000000000000000000",
        "005effffff901ffffffffff1000000000000000000000000",
        "0002affffffbdffffffffff1000000000000000000000000",
        "0000027bdfffffffffffffc0000000000000000000000000" };
    // clang-format on
    inline constexpr int kSmallW = 24, kSmallH = 16, kLargeW = 48, kLargeH = 32;

    // the coverage of a pixel, 0..15
    inline int coverage(char hex)
    {
        return hex <= '9' ? hex - '0' : hex - 'a' + 10;
    }
} // namespace DmajorsoundLogo
