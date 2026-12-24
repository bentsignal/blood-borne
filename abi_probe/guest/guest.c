/* Stand-in for PS4 code: compiled as System V x86-64 ELF, linked flat at 0, position independent.
 * It checks what it gets back and returns 0, or the number of the check that failed. */
typedef unsigned long u64;
typedef struct {
    u64 (*ints10)(u64,u64,u64,u64,u64,u64,u64,u64,u64,u64);
    double (*mixed)(int,double,u64,float,double,int,float,u64,u64,u64,u64,double);
    double (*floats10)(double,double,double,double,double,double,double,double,double,double);
    u64 (*log)(const char *fmt, ...);
    volatile u64 *guarded;
} Host;
__attribute__((section(".text.entry"))) u64 guest_main(const Host *h, u64 seed, double x) {
    u64 keep = seed * 3 + 1;
    for (u64 i = 0; i < 4; ++i) {
        u64 s = seed + i;
        if (h->ints10(s,2,3,4,5,6,7,8,9,10) != s + 2*2+3*3+4*4+5*5+6*6+7*7+8*8+9*9+10*10) return 1;
        double m = h->mixed(-3, x, s, 0.5f, 2.25, 7, 1.5f, 11, 12, 13, 14, 100.0);
        if (m != -3 + x*2 + (double)s*3 + 0.5*4 + 2.25*5 + 7*6 + 1.5*7 + 11*8 + 12*9 + 13*10 + 14*11 + 100.0*12) return 2;
        if (h->floats10(1,2,3,4,5,6,7,8,9,x) != 1+4+9+16+25+36+49+64+81+x*10) return 3;
        /* Everything the PS4 convention lets a function destroy and Windows wants kept. */
        __asm__ volatile("pcmpeqd %%xmm6,%%xmm6\n pcmpeqd %%xmm7,%%xmm7\n pcmpeqd %%xmm8,%%xmm8\n"
            "pcmpeqd %%xmm9,%%xmm9\n pcmpeqd %%xmm10,%%xmm10\n pcmpeqd %%xmm11,%%xmm11\n pcmpeqd %%xmm12,%%xmm12\n"
            "pcmpeqd %%xmm13,%%xmm13\n pcmpeqd %%xmm14,%%xmm14\n pcmpeqd %%xmm15,%%xmm15\n mov $-1,%%rdi\n mov $-1,%%rsi\n"
            ::: "xmm6","xmm7","xmm8","xmm9","xmm10","xmm11","xmm12","xmm13","xmm14","xmm15","rdi","rsi");
    }
    if (h->guarded) {
        if (h->log("%s %d %f %d %d %d %d %f", "yharnam", 42, x, 1, 2, 3, 4, 2.5) != 42+1+2+3+4) return 4;
        *h->guarded = 0xB100D;                      /* faults; the host must open the page and resume */
        if (*h->guarded != 0xB100D) return 5;
    }
    return keep == seed * 3 + 1 ? 0 : 6;
}
