#include "claro.h"
#include <math.h>
#include <stdio.h>

#define PIVOT_COUNTS  2600    // giro sobre su eje (≈0.25 m/s por oruga; con menos no vence la fricción)
#define FWD_COUNTS    1800    // avance recto (≈0.13 m/s)
#define PULSE_MS      80      // pulso de giro entre lecturas (≈10°)
#define SCAN_PULSES   36      // pulsos del barrido: debe dar más de una vuelta
#define STEP_MS       1000    // tramo de avance (≈13 cm)
#define SETTLE_MS     150     // espera a que se detenga antes de medir
#define PULSE_SETTLE_MS 60    // espera después de cada pulso (que deje de mecerse)
#define SCAN_READS    8       // lecturas por muestra del barrido (quieto)
#define MEASURE_READS 32      // lecturas de la medición quieta (antes y después del tramo)
#define AMP_FLAT      12.0f   // µs (suma de 5 sensores): barrido más plano que esto = llegó
#define LOBE_FRAC     0.25f   // "ya está en lo claro": a menos de 25 % de la amplitud del mínimo...
#define LOBE_MIN_US   4.0f    // ...o de esto (ruido)
#define IMPROVE_MIN   2.0f    // µs: un tramo que no aclara al menos esto no cuenta como mejora
#define MAX_FAILS     2       // tramos seguidos sin mejora para declarar que llegó
#define MAX_STEPS     25

static float scan_log[SCAN_PULSES];

// Suma de los 5 sensores (µs; menor = más claro). Negativa si algún sensor no bajó.
static float level(const claro_hw_t *hw, int n) {
    float t[CLARO_SENSORS];
    if (!hw->read(t, n)) return -1.0f;
    float s = 0.0f;
    for (int i = 0; i < CLARO_SENSORS; i++) s += t[i];
    return s;
}

// Un pulso de giro (dir = +1 izquierda, −1 derecha) y una lectura ya quieto: mientras
// gira, las orugas mecen el chasis y la lectura brinca ±100 µs (lab 30/11).
// false = hay que terminar (*end dice por qué).
static bool pulse_and_read(const claro_hw_t *hw, int dir, float *v, claro_result_t *end) {
    if (hw->stop_requested()) { *end = CLARO_PARO; return false; }
    hw->motors(-dir * PIVOT_COUNTS, dir * PIVOT_COUNTS);
    hw->wait_ms(PULSE_MS);
    hw->motors(0, 0);
    hw->wait_ms(PULSE_SETTLE_MS);
    *v = level(hw, SCAN_READS);
    if (*v < 0.0f) { *end = CLARO_SIN_PISO; return false; }
    return true;
}

// 1. Barrido a la izquierda por pulsos: lo más claro (lo) y la amplitud del gris alrededor.
static bool scan(const claro_hw_t *hw, float *lo, float *amp, claro_result_t *end) {
    float hi = -INFINITY;
    *lo = INFINITY;
    for (int k = 0; k < SCAN_PULSES; k++) {
        if (!pulse_and_read(hw, 1, &scan_log[k], end)) return false;
        *lo = fminf(*lo, scan_log[k]);
        hi = fmaxf(hi, scan_log[k]);
    }
    *amp = hi - *lo;
    return true;
}

// 3. Sigue girando por pulsos hasta volver a lo más claro: entra a la zona clara del
// barrido, sigue mientras se aclare y, en cuanto se oscurece, regresa un pulso.
static bool align(const claro_hw_t *hw, float lo, float amp, claro_result_t *end) {
    float thr = lo + fmaxf(LOBE_MIN_US, LOBE_FRAC * amp), prev = INFINITY, v;
    for (int k = 0; k < SCAN_PULSES; k++) {
        if (!pulse_and_read(hw, 1, &v, end)) return false;
        if (prev < INFINITY && v > prev) return pulse_and_read(hw, -1, &v, end);
        if (v <= thr) prev = v;
    }
    printf("# no se volvio a encontrar lo mas claro en %d pulsos; avanza asi\n", SCAN_PULSES);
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
            for (int i = 0; i < SCAN_PULSES; i++) printf("B,%d,%d,%.1f\n", k, i + 1, scan_log[i]);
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
