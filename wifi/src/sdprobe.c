/* sdprobe.c — is the SD card readable after WiFi has had its controller?
 *
 * Sent with WiFi Load (tools/wifipush.py --wrap). The kernel normally mounts the card
 * before main and before anything is drawn (bareMetalMain.c); here that start is replaced
 * by one that does not, and the same steps are done one by one from the program, each
 * announced on the screen first: a step that never comes back leaves its name there.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "uvm2_draw.h"
#include "uvm2_text.h"
#include "uvm2_sd.h"
#include "baremetal/pi_support.h"
#include "baremetal/ff.h"

uint32_t uvm2_now_us(void);
void sys_time_init(void);
/* the RUNTIME's main (the build renames this file's own main to uvm2_game_main) */
int runtime_main(int argc, char *argv[]) __asm__("main");

/* the kernel's start, without the card (this definition is taken instead of the library's) */
void kernelMain(unsigned int r0, unsigned int r1, unsigned int atags)
{
    (void)r0; (void)r1; (void)atags;
    sys_time_init();
    for (;;) runtime_main(0, 0);
}

#define LINES 10
#define LINE_LEN 31
#define LEFT (-115)
#define TOP_Y 100
#define STEP 20
#define SCALE 3
#define BRIGHT 0x70
#define REG(a) (*(volatile uint32_t *)(a))
#define GPFSEL4 REG(0x3F200010u)
#define GPFSEL5 REG(0x3F200014u)
#define EMMC(o) REG(0x3F300000u + (o))

static char s_line[LINES][LINE_LEN];
static int  s_lines;

static void show(void)
{
    uvm2_draw_intensity(BRIGHT);
    for (int i = 0; i < s_lines; i++) uvm2_print_text(LEFT, TOP_Y - i * STEP, s_line[i], SCALE, BRIGHT);
    uvm2_frame_end();
    uvm2_frame_begin();
}
static void line(const char *f, ...) __attribute__((format(printf, 1, 2)));
static void line(const char *f, ...)
{
    va_list ap;
    if (s_lines >= LINES) return;
    va_start(ap, f);
    vsnprintf(s_line[s_lines], LINE_LEN, f, ap);
    va_end(ap);
    for (char *c = s_line[s_lines]; *c; c++) if (*c >= 'a' && *c <= 'z') *c -= 32;
    s_lines++;
    for (int i = 0; i < 3; i++) show();         /* up before the step it names begins */
}

static void regs(const char *when)
{
    line("%s F4 %08lX F5 %08lX", when, (unsigned long)GPFSEL4, (unsigned long)GPFSEL5);
    line("C0 %08lX C1 %08lX", (unsigned long)EMMC(0x28), (unsigned long)EMMC(0x2C));
    line("ST %08lX IN %08lX", (unsigned long)EMMC(0x24), (unsigned long)EMMC(0x30));
}

static int mount(const char *name)
{
    line("%s ...", name);
    const uint32_t t0 = uvm2_now_us();
    const FRESULT r = f_mount(&fat_fs, (const TCHAR *)"", (BYTE)1);
    s_lines--;
    line("%s RC %d %lu MS", name, (int)r, (unsigned long)((uvm2_now_us() - t0) / 1000u));
    return r == FR_OK;
}

int main(void)
{
    line("SDPROBE 2");
    lib_bcm2835_vc_set_power_state(BCM2835_VC_POWER_ID_SDCARD, BCM2835_VC_SET_POWER_STATE_ON_WAIT);
    int ok = mount("MOUNT 1");
    if (!ok) {
        line("POWER CYCLE ...");
        lib_bcm2835_vc_set_power_state(BCM2835_VC_POWER_ID_SDCARD, BCM2835_VC_SET_POWER_STATE_OFF_WAIT);
        const uint32_t t0 = uvm2_now_us();
        while ((uint32_t)(uvm2_now_us() - t0) < 300000u) { }
        lib_bcm2835_vc_set_power_state(BCM2835_VC_POWER_ID_SDCARD, BCM2835_VC_SET_POWER_STATE_ON_WAIT);
        s_lines--;
        ok = mount("MOUNT 2");
    }
    if (ok) {
        uvm2_sd_file f = {0};
        const int o = uvm2_sd_open("config/wifi.cfg", &f);
        line("OPEN CFG %d LEN %lu", o, o ? (unsigned long)f.len : 0ul);
        if (o) {
            /* its bytes are counted, never shown */
            static unsigned char small[512];
            line("READ CFG ...");
            const uint32_t n = uvm2_sd_next(&f, small, sizeof small);
            memset(small, 0, sizeof small);
            s_lines--;
            line("READ CFG %lu", (unsigned long)n);
            uvm2_sd_close(&f);
        }
        {
            /* a file of many clusters, in pieces as a program reads one */
            static unsigned char big[32768];
            uvm2_sd_file g = {0};
            line("READ BIG ...");
            uint32_t total = 0, n;
            const uint32_t t0 = uvm2_now_us();
            if (uvm2_sd_open("wifi/brcmfmac43436-sdio.bin", &g)) {
                while ((n = uvm2_sd_next(&g, big, sizeof big)) != 0) total += n;
                uvm2_sd_close(&g);
            }
            s_lines--;
            line("READ BIG %lu %lu MS", (unsigned long)total, (unsigned long)((uvm2_now_us() - t0) / 1000u));
        }
        {
            static const unsigned char text[] = "sdprobe wrote this\n";
            line("WRITE ...");
            const int w = uvm2_sd_write("sdprobe.txt", text, sizeof text - 1);
            s_lines--;
            line("WRITE %d", w);
        }
    }
    if (s_lines < LINES) line("END");
    for (;;) show();
}
