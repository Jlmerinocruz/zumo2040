#include "claro.h"
#include <math.h>
#include <stdio.h>

#define PIVOT_COUNTS  2600    // giro sobre su eje (≈0.25 m/s por oruga; con menos no vence la fricción)
#define FWD_COUNTS    1800    // avance recto (≈0.13 m/s)
#define SCAN_MS       4000    // barrido: más de una vuelta (180° tardó 1.3 s el 30/11)
#define ALIGN_MAX_MS  4000    // si no vuelve a encontrar lo más claro en esto, avanza así
#define STEP_MS       1000    // tramo de avance (≈13 cm)
#define SETTLE_MS     150     // espera a que se detenga antes de medir
#define SCAN_READS    4       // lecturas por muestra del barrido (≈9 ms por muestra)
#define MEASURE_READS 32      // lecturas de la medición quieta (antes y después del tramo)
#define SMOOTH        5       // muestras del promedio móvil del barrido
#define AMP_FLAT      12.0f   // µs (suma de 5 sensores): barrido más plano que esto = llegó
#define LOBE_FRAC     0.3f    // "ya viene lo claro": a menos de 30 % de la amplitud del mínimo
#define PASS_FRAC     0.15f   // "ya se pasó": subió 15 % de la amplitud sobre el mínimo...
#define PASS_MIN_US   3.0f    // ...y al menos esto (ruido)
#define IMPROVE_MIN   2.0f    // µs: un tramo que no aclara al menos esto no cuenta como mejora
#define MAX_FAILS     2       // tramos seguidos sin mejora para declarar que llegó
#define MAX_STEPS     25
#define MAX_SAMPLES   512

typedef struct {
    float v[SMOOTH];
    uint32_t t[SMOOTH];
    int n, k;
} smooth_t;

static struct {
    uint16_t t_ms[MAX_SAMPLES];
    float v[MAX_SAMPLES];
    int n;
} scan_log;

// Suma de los 5 sensores (µs; menor = más claro). Negativa si algún sensor no bajó.
static float level(const claro_hw_t *hw, int n) {
    float t[CLARO_SENSORS];
    if (!hw->read(t, n)) return -1.0f;
    float s = 0.0f;
    for (int i = 0; i < CLARO_SENSORS; i++) s += t[i];
    return s;
}

// Agrega una muestra; con la ventana llena deja el promedio y el tiempo de la muestra
// de en medio (así el mínimo no queda atrasado por el filtro).
static bool smooth_push(smooth_t *s, float v, uint32_t t, float *v_out, uint32_t *t_out) {
    s->v[s->k] = v;
    s->t[s->k] = t;
    s->k = (s->k + 1) % SMOOTH;
    if (s->n < SMOOTH) s->n++;
    if (s->n < SMOOTH) return false;
    float sum = 0.0f;
    for (int i = 0; i < SMOOTH; i++) sum += s->v[i];
    *v_out = sum / SMOOTH;
    *t_out = s->t[(s->k + SMOOTH / 2) % SMOOTH];
    return true;
}

// Una muestra del barrido. false = hay que terminar (*end dice por qué).
static bool sample(const claro_hw_t *hw, float *v, claro_result_t *end) {
    if (hw->stop_requested()) { *end = CLARO_PARO; return false; }
    *v = level(hw, SCAN_READS);
    if (*v < 0.0f) { *end = CLARO_SIN_PISO; return false; }
    return true;
}

// 1. Barrido girando a la izquierda: lo más claro (lo) y la amplitud del gris alrededor.
static bool scan(const claro_hw_t *hw, float *lo, float *amp, claro_result_t *end) {
    smooth_t sm = {0};
    float hi = -INFINITY, v, vs;
    uint32_t ts, t0 = hw->now_ms();
    *lo = INFINITY;
    scan_log.n = 0;
    hw->motors(-PIVOT_COUNTS, PIVOT_COUNTS);
    while (hw->now_ms() - t0 < SCAN_MS) {
        if (!sample(hw, &v, end)) return false;
        uint32_t t = hw->now_ms();
        if (scan_log.n < MAX_SAMPLES) {
            scan_log.t_ms[scan_log.n] = (uint16_t)(t - t0);
            scan_log.v[scan_log.n++] = v;
        }
        if (smooth_push(&sm, v, t, &vs, &ts)) {
            *lo = fminf(*lo, vs);
            hi = fmaxf(hi, vs);
        }
    }
    *amp = hi - *lo;
    return true;
}

// 3. Sigue girando hasta volver a pasar por lo más claro y regresa lo que se pasó.
static bool align(const claro_hw_t *hw, float lo, float amp, claro_result_t *end) {
    smooth_t sm = {0};
    bool in_lobe = false;
    float best = INFINITY, v, vs;
    uint32_t ts, t_best = 0, t0 = hw->now_ms();
    float pass = fmaxf(PASS_MIN_US, PASS_FRAC * amp);
    while (hw->now_ms() - t0 < ALIGN_MAX_MS) {
        if (!sample(hw, &v, end)) return false;
        if (!smooth_push(&sm, v, hw->now_ms(), &vs, &ts)) continue;
        if (!in_lobe && vs > lo + LOBE_FRAC * amp) continue;
        in_lobe = true;
        if (vs < best) {
            best = vs;
            t_best = ts;
        } else if (vs > best + pass) {
            uint32_t back = hw->now_ms() - t_best;
            hw->motors(PIVOT_COUNTS, -PIVOT_COUNTS);
            hw->wait_ms(back);
            hw->motors(0, 0);
            return true;
        }
    }
    hw->motors(0, 0);
    printf("# no se volvio a encontrar lo mas claro en %d ms; avanza asi\n", ALIGN_MAX_MS);
    return true;
}

// 4. Avanza un tramo. false si se pidió paro.
static bool step(const claro_hw_t *hw) {
    uint32_t t0 = hw->now_ms();
    hw->motors(FWD_COUNTS, FWD_COUNTS);
    while (hw->now_ms() - t0 < STEP_MS) {
        if (hw->stop_requested()) return false;
        hw->wait_ms(10);
    }
    hw->motors(0, 0);
    hw->wait_ms(SETTLE_MS);
    return true;
}

static claro_result_t run(const claro_hw_t *hw) {
    claro_result_t end;
    int fails = 0;
    for (int k = 1; k <= MAX_STEPS; k++) {
        float lo, amp;
        if (!scan(hw, &lo, &amp, &end)) return end;
        if (amp < AMP_FLAT) {
            hw->motors(0, 0);
            printf("P,%d,%.1f,,,\n", k, amp);
            return CLARO_PLANO;
        }
        if (!align(hw, lo, amp, &end)) return end;
        hw->wait_ms(SETTLE_MS);
        float before = level(hw, MEASURE_READS);
        if (before < 0.0f) return CLARO_SIN_PISO;
        if (!step(hw)) return CLARO_PARO;
        float after = level(hw, MEASURE_READS);
        if (after < 0.0f) return CLARO_SIN_PISO;
        fails = (after < before - IMPROVE_MIN) ? 0 : fails + 1;
        if (hw->print_scan)
            for (int i = 0; i < scan_log.n; i++)
                printf("B,%d,%u,%.1f\n", k, scan_log.t_ms[i], scan_log.v[i]);
        printf("P,%d,%.1f,%.1f,%.1f,%.1f\n", k, amp, before, after, before - after);
        if (fails >= MAX_FAILS) return CLARO_SIN_MEJORA;
    }
    return CLARO_MAX_PASOS;
}

claro_result_t claro_run(const claro_hw_t *hw) {
    printf("# P,paso,amplitud_us,antes_us,despues_us,mejora_us (suma de los 5 sensores; menor = mas claro)\n");
    claro_result_t r = run(hw);
    hw->motors(0, 0);
    printf("# fin: %s\n", claro_result_name(r));
    return r;
}

const char *claro_result_name(claro_result_t r) {
    switch (r) {
    case CLARO_PLANO:      return "LLEGO (el gris ya no cambia alrededor)";
    case CLARO_SIN_MEJORA: return "LLEGO (dos tramos sin aclararse)";
    case CLARO_PARO:       return "PARO (boton B)";
    case CLARO_SIN_PISO:   return "SIN PISO (sensores sin descarga)";
    case CLARO_MAX_PASOS:  return "SE ACABARON LOS PASOS";
    }
    return "?";
}
