/* Campaign 2, part D: float workloads on the CPU alone, built twice from this
 * source: -march=rv32im -mabi=ilp32 (software floats from libgcc) and
 * -march=rv32imf_zicsr -mabi=ilp32f (RV32F instructions).
 *   -DWORKLOAD=5  float matrix multiply at campaign 1's three sizes
 *   -DWORKLOAD=6  the float MNIST MLP on one image
 *   -DWORKLOAD=7  vector normalize (256 vectors) and pairwise distances
 *   -DWORKLOAD=8  campaign 3's kernels: vector add and sum (1,024), transpose
 *                 (32 x 32), 5-point stencil (1,024)
 *                 (48 points): divides and square roots
 * Results go to the report page as checksums of the FP32 bit patterns (and,
 * for the MLP, the ten logits); the host computes the same kernels
 * (float_kernels.h) and compares bit for bit.
 */
#include <stdint.h>
#include "system.h"
#include "float_kernels.h"
#if WORKLOAD == 6
#include "images.h"
#include "model_float.h"
#endif

#define REG(address) (*(volatile uint32_t*)(address))
struct report {
    uint32_t magic, workload, n, status, sections, commands;
    uint32_t cycles[58];
};
#define REPORT ((volatile struct report*)0x3f000)
#define RESULTS ((volatile uint32_t*)0x3f100)

static uint32_t now(void) { return REG(TIMER_COUNT); }
static uint32_t section_start;
static void begin(void) { section_start = now(); }
static void end(void) {
    const uint32_t s = REPORT->sections;
    REPORT->cycles[s] = now() - section_start;
    REPORT->sections = s + 1;
}
static void put(const char* s) { while (*s) REG(CONSOLE_TX) = (uint8_t)*s++; }

#if WORKLOAD == 5
static const uint32_t shapes[3][3] = {{4, 32, 16}, {8, 64, 32}, {16, 64, 64}};
static float x[16 * 64], w[64 * 64], out[16 * 64];
static void run(void) {
    for (int s = 0; s < 3; ++s) {
        const uint32_t rows = shapes[s][0], inputs = shapes[s][1], outputs = shapes[s][2];
        for (uint32_t i = 0; i < rows * inputs; ++i) x[i] = fk_random();
        for (uint32_t i = 0; i < inputs * outputs; ++i) w[i] = fk_random();
        begin();
        fk_matmul(x, w, out, rows, inputs, outputs);
        end();
        RESULTS[s] = fk_checksum(out, rows * outputs);
    }
}
#elif WORKLOAD == 6
static float image[784], hidden[64], logits[10];
static void run(void) {
    for (uint32_t k = 0; k < 784; ++k) image[k] = (float)images[k] / 127.0f;
    begin();
    fk_mlp(image, (const float*)(const void*)fmlp_w1, (const float*)(const void*)fmlp_b1, (const float*)(const void*)fmlp_w2,
           (const float*)(const void*)fmlp_b2, hidden, logits);
    end();
    for (uint32_t j = 0; j < 10; ++j) { fk_bits b; b.f = logits[j]; RESULTS[j] = b.u; }
}
#elif WORKLOAD == 7
static float vectors[256 * 3], points[48 * 2];
static void run(void) {
    for (uint32_t i = 0; i < 256 * 3; ++i) vectors[i] = fk_random();
    for (uint32_t i = 0; i < 48 * 2; ++i) points[i] = fk_random();
    begin();
    fk_normalize(vectors, 256);
    end();
    RESULTS[0] = fk_checksum(vectors, 256 * 3);
    begin();
    const float total = fk_distances(points, 48);
    end();
    fk_bits b; b.f = total;
    RESULTS[1] = b.u;
}
#elif WORKLOAD == 8
static float a[1024], b[1024], c[1024];
static void run(void) {
    for (uint32_t i = 0; i < 1024; ++i) a[i] = fk_random();
    for (uint32_t i = 0; i < 1024; ++i) b[i] = fk_random();
    begin();
    fk_vector_add(a, b, c, 1024);
    end();
    RESULTS[0] = fk_checksum(c, 1024);
    begin();
    const float total = fk_sum(a, 1024);
    end();
    fk_bits t; t.f = total;
    RESULTS[1] = t.u;
    begin();
    fk_transpose(a, c, 32, 32);
    end();
    RESULTS[2] = fk_checksum(c, 1024);
    begin();
    fk_stencil5(a, c, 1024);
    end();
    RESULTS[3] = fk_checksum(c, 1024);
}
#endif

int main(void) {
    REPORT->magic = 0x32434341u;   /* "ACC2" */
    REPORT->workload = WORKLOAD;
    REPORT->status = 0;
    REPORT->sections = 0;
    REPORT->n = 0;
    run();
    put("done\n");
    return 0;
}
