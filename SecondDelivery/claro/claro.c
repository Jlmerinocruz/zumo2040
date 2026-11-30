#include "claro.h"
#include <stdio.h>

#define PIVOT_COUNTS  2600    // giro sobre su eje (≈0.25 m/s por oruga; con menos no vence la fricción)
#define FWD_COUNTS    1800    // avance recto (≈0.13 m/s)
#define STEP_MS       1000    // tramo de prueba (≈13 cm)
#define MAX_STRETCH   3       // si arranca en zona plana alarga el tramo: ×1, ×2, ×3 (≈13, 26, 40 cm)
#define TURN_MS       500     // giro entre intentos (≈70°; 180° tardó 1.3 s el 30/11)
#define SETTLE_MS     200     // espera a que deje de mecerse antes de medir
#define MEASURE_READS 32      // lecturas de cada medición (siempre quieto)
#define IMPROVE_MIN   15.0f   // µs (suma de 5 sensores): menos que esto no cuenta como mejora (brillos)
#define MAX_TRIES     6       // intentos sin mejorar (más de una vuelta) con un largo de tramo
#define MAX_STEPS     80

// Suma de los 5 sensores (µs; menor = más claro). Negativa si algún sensor no bajó.
static float level(const claro_hw_t *hw) {
    float t[CLARO_SENSORS];
    if (!hw->read(t, MEASURE_READS)) return -1.0f;
    float s = 0.0f;
    for (int i = 0; i < CLARO_SENSORS; i++) s += t[i];
    return s;
}

// Mueve los motores ms y se detiene. false si se pidió paro.
static bool move(const claro_hw_t *hw, int32_t left, int32_t right, uint32_t ms) {
    uint32_t t0 = hw->now_ms();
    hw->motors(left, right);
    while (hw->now_ms() - t0 < ms) {
        if (hw->stop_requested()) return false;
        hw->wait_ms(10);
    }
    hw->motors(0, 0);
    hw->wait_ms(SETTLE_MS);
    return true;
}

static claro_result_t run(const claro_hw_t *hw, bool dark) {
    float here = level(hw);
    if (here < 0.0f) return CLARO_SIN_PISO;
    int tries = 0, stretch = 1;
    bool moved = false;            // ya mejoró alguna vez
    for (int k = 1; k <= MAX_STEPS; k++) {
        uint32_t step_ms = (uint32_t)stretch * STEP_MS;
        if (!move(hw, FWD_COUNTS, FWD_COUNTS, step_ms)) return CLARO_PARO;
        float there = level(hw);
        if (there < 0.0f) return CLARO_SIN_PISO;
        bool better = dark ? there > here + IMPROVE_MIN : there < here - IMPROVE_MIN;
        printf("P,%d,%c,%d,%.1f,%.1f,%.1f\n", k, better ? 'A' : 'R', stretch, here, there, here - there);
        if (better) {               // mejoró: se queda ahí y sigue en la misma dirección
            here = there;
            tries = 0;
            stretch = 1;
            moved = true;
            continue;
        }
        // No mejoró: regresa, gira y prueba otra dirección. Si ya dio la vuelta y todavía
        // no se ha movido, arrancó en una zona plana a esa escala: alarga el tramo.
        if (!move(hw, -FWD_COUNTS, -FWD_COUNTS, step_ms)) return CLARO_PARO;
        if (++tries >= MAX_TRIES) {
            if (moved || stretch == MAX_STRETCH) return CLARO_SIN_MEJORA;
            stretch++;
            tries = 0;
        }
        if (!move(hw, -PIVOT_COUNTS, PIVOT_COUNTS, TURN_MS)) return CLARO_PARO;
        here = level(hw);           // los sensores se movieron al girar: nueva referencia
        if (here < 0.0f) return CLARO_SIN_PISO;
    }
    return CLARO_MAX_PASOS;
}

claro_result_t claro_run(const claro_hw_t *hw, bool dark) {
    printf("# hacia lo mas %s. P,paso,accion (A = avanzo y mejoro, R = regresa y gira),largo (x13 cm),aqui_us,"
           "alla_us,diferencia_us (suma de los 5 sensores; menor = mas claro)\n", dark ? "oscuro" : "claro");
    claro_result_t r = run(hw, dark);
    hw->motors(0, 0);
    printf("# fin: %s\n", claro_result_name(r));
    return r;
}

const char *claro_result_name(claro_result_t r) {
    switch (r) {
    case CLARO_SIN_MEJORA: return "LLEGO (ninguna direccion mejora)";
    case CLARO_PARO:       return "PARO (boton B)";
    case CLARO_SIN_PISO:   return "SIN PISO (sensores sin descarga)";
    case CLARO_MAX_PASOS:  return "SE ACABARON LOS PASOS";
    }
    return "?";
}
