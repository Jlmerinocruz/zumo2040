#include "claro.h"
#include <math.h>
#include <stdio.h>

#define PIVOT_COUNTS  2600    // giro sobre su eje (≈0.25 m/s por oruga; con menos no vence la fricción)
#define FWD_COUNTS    1800    // avance recto (≈0.13 m/s)
#define STEP_MS       1000    // tramo de prueba (≈13 cm)
#define TURN_MS       500     // giro entre intentos (≈70°; 180° tardó 1.3 s el 30/11)
#define SETTLE_MS     200     // espera a que deje de mecerse antes de medir
#define MEASURE_READS 32      // lecturas de cada medición (siempre quieto)
#define IMPROVE_MIN   15.0f   // µs (suma de 5 sensores): menos que esto no cuenta como mejora (brillos)
#define MAX_TRIES     6       // intentos sin mejorar (más de una vuelta) con un largo de tramo
#define MAX_STEPS     60
#define ESCAPE_R      0.70f   // m: más cerca que esto de la esquina blanca el gris es plano
#define CAM_TOL_RAD   0.35f   // rad (20°): error de rumbo aceptado antes de avanzar
#define CAM_TURN_MS   120     // pulso de giro para orientarse con la cámara
#define CAM_FWD_MS    600     // tramo de avance con la cámara (≈7 cm, medido el 30/11)
#define CAM_FWD_V     0.12f   // m/s reales con FWD_COUNTS (log del 30/11)
#define CAM_MOVES     40      // movimientos máximos con la cámara
#define RETURN_TOL    0.03f   // m: al regresar al punto más oscuro/claro, "ya llegó"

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

// Movimiento con la cámara: away = se aleja de (tx, ty) hasta estar a r m; si no, va
// hacia (tx, ty) hasta estar a menos de r. Imprime cada pose con la etiqueta tag.
// false = paro.
static bool cam_drive(const claro_hw_t *hw, float tx, float ty, bool away, float r, char tag) {
    for (int k = 0; k < CAM_MOVES; k++) {
        float x, y, th;
        if (!hw->pose(&x, &y, &th)) {
            printf("# sin pose de la camara\n");
            return true;
        }
        float dx = x - tx, dy = y - ty, d = sqrtf(dx * dx + dy * dy);
        float want = away ? atan2f(dy, dx) : atan2f(-dy, -dx);
        float err = remainderf(want - th, 6.2831853f);
        printf("%c,%d,%.3f,%.3f,%.0f,%.3f,%.0f\n", tag, k, x, y, th * 57.2958f, d, err * 57.2958f);
        if (away ? d >= r : d <= r) return true;
        uint32_t fwd_ms = away ? CAM_FWD_MS : (uint32_t)fminf(CAM_FWD_MS, d / CAM_FWD_V * 1000.0f);
        bool ok = fabsf(err) > CAM_TOL_RAD
                      ? (err > 0 ? move(hw, -PIVOT_COUNTS, PIVOT_COUNTS, CAM_TURN_MS)
                                 : move(hw, PIVOT_COUNTS, -PIVOT_COUNTS, CAM_TURN_MS))
                      : move(hw, FWD_COUNTS, FWD_COUNTS, fwd_ms);
        if (!ok) return false;
    }
    printf("# no llego en %d movimientos con la camara\n", CAM_MOVES);
    return true;
}

typedef struct {
    float level, x, y;
    bool has_pose;
} best_t;

// Guarda la lectura si es la mejor hasta ahora, con la pose de la cámara si hay.
static void keep_best(const claro_hw_t *hw, best_t *b, float v, bool dark) {
    if (dark ? v <= b->level : v >= b->level) return;
    float th;
    b->level = v;
    b->has_pose = hw->pose && hw->pose(&b->x, &b->y, &th);
}

static claro_result_t search(const claro_hw_t *hw, bool dark, best_t *best) {
    float here = level(hw);
    if (here < 0.0f) return CLARO_SIN_PISO;
    keep_best(hw, best, here, dark);
    int tries = 0;
    for (int k = 1; k <= MAX_STEPS; k++) {
        if (!move(hw, FWD_COUNTS, FWD_COUNTS, STEP_MS)) return CLARO_PARO;
        float there = level(hw);
        if (there < 0.0f) return CLARO_SIN_PISO;
        bool better = dark ? there > here + IMPROVE_MIN : there < here - IMPROVE_MIN;
        printf("P,%d,%c,%.1f,%.1f,%.1f\n", k, better ? 'A' : 'R', here, there, here - there);
        if (better) {               // mejoró: se queda ahí y sigue en la misma dirección
            here = there;
            tries = 0;
            keep_best(hw, best, here, dark);
            continue;
        }
        // No mejoró: regresa, gira y prueba otra dirección.
        if (!move(hw, -FWD_COUNTS, -FWD_COUNTS, STEP_MS)) return CLARO_PARO;
        if (++tries >= MAX_TRIES) return CLARO_SIN_MEJORA;
        if (!move(hw, -PIVOT_COUNTS, PIVOT_COUNTS, TURN_MS)) return CLARO_PARO;
        here = level(hw);           // los sensores se movieron al girar: nueva referencia
        if (here < 0.0f) return CLARO_SIN_PISO;
    }
    return CLARO_MAX_PASOS;
}

static claro_result_t run(const claro_hw_t *hw, bool dark, const claro_corner_t *corner) {
    // Apoyo de la cámara: sale de la zona plana alrededor de la esquina blanca.
    if (dark && corner && hw->pose && !cam_drive(hw, corner->x, corner->y, true, ESCAPE_R, 'E'))
        return CLARO_PARO;
    best_t best = {.level = dark ? -INFINITY : INFINITY};
    claro_result_t r = search(hw, dark, &best);
    // Al buscar se pasa de largo y, al regresar y girar, se va corriendo: con la cámara
    // vuelve al punto donde midió lo más oscuro (o claro).
    if (r == CLARO_SIN_MEJORA && best.has_pose) {
        printf("# regresa a donde midio %.1f us\n", best.level);
        if (!cam_drive(hw, best.x, best.y, false, RETURN_TOL, 'V')) return CLARO_PARO;
        float v = level(hw);
        if (v >= 0.0f) printf("# lectura final %.1f us (la mejor fue %.1f us)\n", v, best.level);
    }
    return r;
}

claro_result_t claro_run(const claro_hw_t *hw, bool dark, const claro_corner_t *corner) {
    printf("# hacia lo mas %s. E (alejarse de la esquina) / V (volver a lo mejor),mov,x,y,"
           "theta_deg,dist_m,error_rumbo_deg (camara)\n"
           "# P,paso,accion (A = avanzo y mejoro, R = regresa y gira),aqui_us,alla_us,diferencia_us"
           " (suma de los 5 sensores; menor = mas claro)\n", dark ? "oscuro" : "claro");
    claro_result_t r = run(hw, dark, corner);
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
