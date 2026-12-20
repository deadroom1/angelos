#include "../lib/types.h"

/* ── 64-bit unsigned division without libgcc ───────────────────────
 * Ubuntu's prebuilt libgcc.a is compiled with Intel CET and its
 * __udivdi3 begins with "endbr32" (F3 0F 1E FB).  QEMU executes that as
 * a NOP, but a real Pentium (and PCem's accurate P54C) raises #UD - the
 * kernel died with "invalid opcode" at __udivdi3 on first64-bit maths.
 *
 * Keeping the helper in our own -march=i586 code means no CET opcodes
 * can ever enter the kernel.  The link no longer uses libgcc at all, so
 * any other missing compiler helper becomes a loud link error instead of
 * a silent runtime fault. */
uint64_t __udivdi3(uint64_t numerator, uint64_t denominator) {
    if (denominator == 0) return 0;   /* kernel callers never divide by 0 */

    uint64_t quotient = 0;
    uint64_t remainder = 0;
    for (int bit = 63; bit >= 0; bit--) {
        remainder = (remainder << 1) | ((numerator >> bit) & 1u);
        if (remainder >= denominator) {
            remainder -= denominator;
            quotient |= (uint64_t)1 << bit;
        }
    }
    return quotient;
}
