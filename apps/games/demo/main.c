/* a tiny PlayStation test program for okOS Games: moves a square with the d-pad, colours it by button,
   beeps while Cross is held. Bare metal, BIOS only for the pads. */
typedef unsigned int u32; typedef unsigned short u16; typedef unsigned char u8;
#define R32(a) (*(volatile u32 *)(a))
#define R16(a) (*(volatile u16 *)(a))
#define GP0 R32(0x1F801810)
#define GP1 R32(0x1F801814)
extern void InitPad(u8 *, int, u8 *, int); extern void StartPad(void); extern void ChangeClearPad(int); extern void ExitCritical(void);
static u8 pad1[34], pad2[34];
static void gpu_wait(void) { while (!(GP1 & (1u << 26))) {} }
static void gp0(u32 v) { gpu_wait(); GP0 = v; }
static void rect(int x, int y, int w, int h, u32 bgr) { gp0(0x60000000 | bgr); gp0((u32)(y << 16 | x)); gp0((u32)(h << 16 | w)); }
static void spu_wait(void) { for (volatile int i = 0; i < 2000; i++) {} }
static void spu_setup(void) {
    R16(0x1F801DAA) = 0xC000;       /* SPU on, unmuted, no transfer */
    R16(0x1F801D80) = 0x3FFF; R16(0x1F801D82) = 0x3FFF;
    R16(0x1F801DAC) = 0x0004;
    R16(0x1F801DA6) = 0x1000 / 8;  /* sound RAM address */
    /* one ADPCM block, 28 samples of square wave, loops on itself */
    u8 blk[16]; blk[0] = 2; blk[1] = 7;
    for (int i = 0; i < 14; i++) blk[2 + i] = i < 7 ? 0x77 : 0x88;
    for (int i = 0; i < 8; i++) R16(0x1F801DA8) = (u16)(blk[2 * i] | blk[2 * i + 1] << 8);
    R16(0x1F801DAA) = 0xC000 | (1 << 4);   /* manual write */
    spu_wait();
    R16(0x1F801DAA) = 0xC000;
    R16(0x1F801C00) = 0x2000; R16(0x1F801C02) = 0x2000;   /* voice 0 volume */
    R16(0x1F801C04) = 0x0400;                              /* pitch: a low beep */
    R16(0x1F801C06) = 0x1000 / 8; R16(0x1F801C0E) = 0x1000 / 8;
    R16(0x1F801C08) = 0x00FF; R16(0x1F801C0A) = 0x0000;
}
int main(void) {
    GP1 = 0x00000000;                 /* reset */
    GP1 = 0x08000001;                 /* 320x240, NTSC, 15-bit */
    GP1 = 0x05000000;                 /* display from VRAM 0,0 */
    GP1 = 0x06C60260; GP1 = 0x07042018;
    GP1 = 0x03000000;                 /* display on */
    gp0(0xE1000400); gp0(0xE3000000); gp0(0xE4000000 | (239 << 10) | 319); gp0(0xE5000000);
    InitPad(pad1, 34, pad2, 34); StartPad(); ChangeClearPad(1); ExitCritical();
    spu_setup();
    int x = 144, y = 104, frame = 0, beeping = 1;
    for (;;) {
        u16 b = (pad1[0] == 0 && pad1[1] == 0x41) ? (u16)~(pad1[2] | pad1[3] << 8) : 0;
        if (b & 0x10) y -= 2; if (b & 0x40) y += 2; if (b & 0x80) x -= 2; if (b & 0x20) x += 2;
        if (x < 0) x = 0; if (x > 288) x = 288; if (y < 0) y = 0; if (y > 208) y = 208;
        u32 bg = (u32)(((frame >> 1) & 63) << 16 | 0x2000 | 0x30);   /* slowly shifting blue */
        rect(0, 0, 320, 240, bg);
        rect(10, 10, 300, 6, 0x00FFFFFF);                              /* a white bar along the top */
        for (int i = 0; i < 16; i++) rect(10 + i * 19, 220, 15, 10, (b >> i & 1) ? 0x0000FF00 : 0x00404040);   /* a light per button */
        u32 c = 0x00FFFFFF;
        if (b & 0x4000) c = 0x00FF8040;      /* cross: blue-ish */
        if (b & 0x2000) c = 0x004040FF;      /* circle: red */
        if (b & 0x8000) c = 0x00FF40FF;      /* square: pink */
        if (b & 0x1000) c = 0x0040FF40;      /* triangle: green */
        rect(x, y, 32, 32, c);
        int want = (b & 0x4000) != 0;
        if (want && !beeping) R16(0x1F801D88) = 1; else if (!want && beeping) R16(0x1F801D8C) = 1;
        beeping = want;
        for (volatile int i = 0; i < 60000; i++) {}
        frame++;
    }
}
