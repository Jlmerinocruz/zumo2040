// Zumo 2040 — Radio y ángulo α con los sensores de reflectancia (pruebas de
// integración 1 y 2 de la entrega final).
//
// En el degradado del tapete el gris depende solo de la distancia r a la esquina
// blanca. Con una tabla de calibración t_i(r) por sensor, cada lectura se convierte a
// un radio por sensor y la recta r_i vs s_i da r0 (radio de S3) y α (ver
// ../alpha/alpha.h; es el MISMO alpha.c que prueba la PC con `make test`).
//
// α = ángulo entre la fila de sensores y la tangente al arco: 0 = el Zumo apunta hacia
// la esquina negra (o hacia la blanca: la fila no tiene frente, α ≡ α + 180°).
// Positivo = el lado derecho (S5) queda más lejos de la esquina blanca. Rango ±90°.
//
// Botón B = ir a la zona más oscura (o más clara, ver B_A_LO_OSCURO) del degradado solo
// con los sensores (../claro/claro.h: avanza un tramo; si mejoró sigue, si no regresa,
// gira y prueba otra dirección). Con el Zumo en marcha, B otra vez = paro.
//
// Cámara (opcional, solo para "ir a lo más oscuro"): recibe LP_POSE (0x100) de la Pico 2 W
// por CAN, como ZumoWaypointFollower. Si arranca cerca de la esquina blanca, donde el
// gris es plano, primero se aleja de ella con la pose; luego deciden los sensores.
//
// Se maneja desde el monitor serial (escribir el comando y "Send"). Comandos:
//   n          nueva calibración (borra la tabla y las estadísticas)
//   x          borra solo las estadísticas (entre la prueba de radio y la de α)
//   c R        calibra en el radio R (m) con α = 0: guarda los 5 tiempos
//   t          imprime la tabla como código C para pegarla en CAL_DEFAULT
//   m          mide r0 y α
//   m R A      mide y compara contra la referencia: radio R (m) y α = A (grados)
//   s          resumen de errores de las mediciones con referencia
//   g          ir a lo más claro
//   o          ir a lo más oscuro
//   p          imprime la pose de la cámara
//   w          guarda la pose actual como esquina blanca (poner el Zumo en la esquina)
// Botón A = "m" sin referencia (prende el LED amarillo mientras lee).
//
// Salida en CSV para el reporte:
//   C,r_m,t1,t2,t3,t4,t5                          (calibración, µs)
//   M,t1..t5,r0_m,alfa_deg,en_tabla[,r_ref,a_ref,err_r_mm,err_a_deg]
//   P,paso,accion,aqui_us,alla_us,mejora_us        ("ir a lo más claro")
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "pico/stdlib.h"
#include <pololu_zumo_2040_robot.h>
#include "alpha.h"
#include "claro.h"
#include "lp_can.h"
#include "reflectance.h"

_Static_assert(REFL_COUNT == ALPHA_SENSORS, "5 sensores en los dos módulos");

#define N_READS     32      // lecturas que se promedian en cada medición (~0.1 s)
#define R_SAME_M    0.005f  // dos calibraciones a menos de esto son el mismo radio
#define DEG         57.2957795f
// Meta del botón B. Hacia lo oscuro funciona mejor: en la zona clara (< 0.9 m) el gris
// casi no cambia y el Zumo se quedaba a medio camino (lab 30/11).
#define B_A_LO_OSCURO true
// Esquina blanca en coordenadas de la cámara (m), medida con "w" en el lab (30/11). Si se
// mueve el tapete o la cámara, volver a mandar "w" con el Zumo en la esquina y pegar aquí
// lo que imprime (NAN = sin apoyo de la cámara).
#define WHITE_X     0.592f
#define WHITE_Y     -1.209f
#define POSE_WAIT_MS 250    // espera un cuadro nuevo de la cámara (~8 por segundo)

// Tabla con la que arranca: calibración del laboratorio (30/11, diagonal hacia el logo,
// α = 0). Abajo de 1 m el degradado deriva ~5 µs, más que su pendiente, así que la zona
// útil es 1.0–1.3 m (ver logs/gris_30nov.txt). Para recalibrar: n, c R ... y pegar "t".
static const alpha_cal_t CAL_DEFAULT = {
    .n = 4,
    .r = {1.000f, 1.100f, 1.200f, 1.300f},
    .t = {
        {103.46f, 115.39f, 133.78f, 165.52f},   // S1
        {71.72f, 76.97f, 96.65f, 116.93f},      // S2
        {52.79f, 56.66f, 68.37f, 85.36f},       // S3
        {71.16f, 81.55f, 96.12f, 118.08f},      // S4
        {96.09f, 105.77f, 127.09f, 149.93f},    // S5
    },
};

static alpha_cal_t cal;

// Errores de las mediciones con referencia (comando "s").
static struct {
    int n;
    float sum_r, sum_a, sq_r, sq_a, max_r, max_a;   // mm y grados, en valor absoluto
} st;

static bool measure(float t[REFL_COUNT]) {
    uint32_t to = refl_read_avg(t, N_READS);
    if (to) {
        printf("# sensores sin descarga (mascara 0x%02lX): ¿Zumo levantado?\n", (unsigned long)to);
        return false;
    }
    return true;
}

// La tabla debe crecer con r en cada sensor (alpha_radius la invierte por tramos).
static void cal_check(void) {
    for (int i = 0; i < ALPHA_SENSORS; i++)
        for (int k = 0; k + 1 < cal.n; k++)
            if (cal.t[i][k + 1] <= cal.t[i][k])
                printf("# AVISO: S%d no crece entre r=%.3f y r=%.3f (%.1f -> %.1f us)\n",
                       i + 1, cal.r[k], cal.r[k + 1], cal.t[i][k], cal.t[i][k + 1]);
}

// Guarda la lectura en el radio r, en orden; si ya había uno igual, lo reemplaza.
static void cal_add(float r) {
    float t[REFL_COUNT];
    if (!measure(t)) return;
    int k = 0;
    while (k < cal.n && cal.r[k] < r - R_SAME_M) k++;
    if (k == cal.n || cal.r[k] > r + R_SAME_M) {
        if (cal.n == ALPHA_MAX_CAL) { printf("# tabla llena (%d radios)\n", ALPHA_MAX_CAL); return; }
        for (int j = cal.n; j > k; j--) {
            cal.r[j] = cal.r[j - 1];
            for (int i = 0; i < ALPHA_SENSORS; i++) cal.t[i][j] = cal.t[i][j - 1];
        }
        cal.n++;
    }
    cal.r[k] = r;
    for (int i = 0; i < ALPHA_SENSORS; i++) cal.t[i][k] = t[i];
    printf("C,%.3f,%.2f,%.2f,%.2f,%.2f,%.2f\n", r, t[0], t[1], t[2], t[3], t[4]);
    printf("# %d radios en la tabla\n", cal.n);
    cal_check();
}

static void cal_print(void) {
    printf("static const alpha_cal_t CAL_DEFAULT = {\n    .n = %d,\n    .r = {", cal.n);
    for (int k = 0; k < cal.n; k++) printf("%s%.3ff", k ? ", " : "", cal.r[k]);
    printf("},\n    .t = {\n");
    for (int i = 0; i < ALPHA_SENSORS; i++) {
        printf("        {");
        for (int k = 0; k < cal.n; k++) printf("%s%.2ff", k ? ", " : "", cal.t[i][k]);
        printf("},   // S%d\n", i + 1);
    }
    printf("    },\n};\n");
}

// Diferencia de ángulos con α ≡ α + 180°, en [−90°, 90°).
static float alpha_diff(float a, float b) {
    float d = fmodf(a - b + 90.0f, 180.0f);
    if (d < 0) d += 180.0f;
    return d - 90.0f;
}

static void run_measure(bool has_ref, float r_ref, float a_ref) {
    if (cal.n < 2) { printf("# primero calibra al menos 2 radios (c R)\n"); return; }
    float t[REFL_COUNT];
    if (!measure(t)) return;
    float a, r0;
    bool in_range = alpha_estimate(&cal, t, &a, &r0);
    a *= DEG;
    printf("M,%.2f,%.2f,%.2f,%.2f,%.2f,%.3f,%.1f,%d", t[0], t[1], t[2], t[3], t[4], r0, a, in_range);
    if (has_ref) {
        float er = (r0 - r_ref) * 1000.0f, ea = alpha_diff(a, a_ref);
        printf(",%.3f,%.1f,%.0f,%.1f", r_ref, a_ref, er, ea);
        st.n++;
        st.sum_r += fabsf(er); st.sq_r += er * er; st.max_r = fmaxf(st.max_r, fabsf(er));
        st.sum_a += fabsf(ea); st.sq_a += ea * ea; st.max_a = fmaxf(st.max_a, fabsf(ea));
    }
    printf("\n# r0 = %.3f m, alfa = %.1f deg%s\n", r0, a,
           in_range ? "" : " (FUERA DE LA TABLA: no confiable)");
}

static void print_stats(void) {
    if (!st.n) { printf("# sin mediciones con referencia (m R A)\n"); return; }
    printf("# %d mediciones | radio: prom |e| %.0f mm, RMS %.0f mm, max %.0f mm"
           " | alfa: prom |e| %.1f deg, RMS %.1f deg, max %.1f deg\n",
           st.n, st.sum_r / st.n, sqrtf(st.sq_r / st.n), st.max_r,
           st.sum_a / st.n, sqrtf(st.sq_a / st.n), st.max_a);
}

static bool can_ok;
static claro_corner_t corner = {WHITE_X, WHITE_Y};

// Pose de la cámara: vacía lo que el MCP2515 tenga guardado (puede ser viejo: solo
// guarda 2 mensajes), espera un cuadro nuevo y se queda con la última pose que llegó.
static bool camera_pose(float *x, float *y, float *theta) {
    if (!can_ok) return false;
    can_frame_t f;
    pose_t p;
    bool got = false;
    while (mcp2515_read_message(&f)) {}
    sleep_ms(POSE_WAIT_MS);
    while (mcp2515_read_message(&f))
        if (lp_decode(&f, &p)) got = true;
    if (!got) return false;
    *x = p.x;
    *y = p.y;
    *theta = p.theta;
    return true;
}

static void print_pose(bool save_corner) {
    float x, y, th;
    if (!camera_pose(&x, &y, &th)) {
        printf("# sin pose de la camara (%s)\n", can_ok ? "¿Pico y camara prendidas? ¿marcador visible?"
                                                         : "MCP2515 no responde: ¿switch en ON?");
        return;
    }
    printf("# pose: x=%.3f y=%.3f theta=%.1f deg\n", x, y, th * DEG);
    if (save_corner) {
        corner = (claro_corner_t){x, y};
        printf("# esquina blanca guardada. Para no repetirlo, en main.c:\n"
               "#define WHITE_X     %.3ff\n#define WHITE_Y     %.3ff\n", x, y);
    }
}

// Funciones del Zumo para claro.c.
static bool claro_read(float t_us[CLARO_SENSORS], int n) { return refl_read_avg(t_us, n) == 0; }
static uint32_t claro_now(void) { return to_ms_since_boot(get_absolute_time()); }
static void claro_wait(uint32_t ms) { sleep_ms(ms); }
static bool claro_stop(void) { return button_b_is_pressed(); }

static const claro_hw_t CLARO_HW = {
    .read = claro_read,
    .motors = motors_set_speeds,
    .now_ms = claro_now,
    .wait_ms = claro_wait,
    .stop_requested = claro_stop,
    .pose = camera_pose,
};

static void wait_release_b(void) {
    while (button_b_is_pressed()) sleep_ms(10);
    sleep_ms(50);
}

// Ir a lo más claro u oscuro: 1 s para quitar la mano, LED amarillo prendido mientras se mueve.
static void run_claro(bool dark) {
    printf("# arranca en 1 s (boton B = paro)\n");
    yellow_led(1);
    sleep_ms(1000);
    if (dark && isnan(corner.x)) printf("# sin esquina blanca (comando w): solo sensores\n");
    claro_run(&CLARO_HW, dark, isnan(corner.x) ? NULL : &corner);
    yellow_led(0);
    wait_release_b();
}

static void help(void) {
    printf("Comandos: n (nueva calibracion) | c R (calibrar en R m, alfa 0) | t (tabla) |\n"
           "          m [R A] (medir; con referencia R m y A deg) | s (resumen) | x (borrar resumen) |\n"
           "          g (ir a lo mas claro) | o (ir a lo mas oscuro) | p (pose camara) |\n"
           "          w (guardar esquina blanca).\n"
           "          Boton A = m, boton B = %s (y paro)\n", B_A_LO_OSCURO ? "o" : "g");
}

static void run_command(char *line) {
    float r = 0.0f, a = 0.0f;
    int k = sscanf(line + 1, "%f %f", &r, &a);
    switch (line[0]) {
    case 'n': cal.n = 0; memset(&st, 0, sizeof st); printf("# tabla y estadisticas borradas\n"); break;
    case 'c':
        if (k >= 1 && r > 0.0f) cal_add(r);
        else printf("# uso: c R   (R en metros, por ejemplo c 1.25)\n");
        break;
    case 't': cal_print(); break;
    case 'm': run_measure(k == 2, r, a); break;
    case 's': print_stats(); break;
    case 'g': run_claro(false); break;
    case 'o': run_claro(true); break;
    case 'p': print_pose(false); break;
    case 'w': print_pose(true); break;
    case 'x': memset(&st, 0, sizeof st); printf("# estadisticas borradas\n"); break;
    default: help();
    }
}

int main(void) {
    stdio_init_all();
    refl_init();
    motors_init();   // después de refl_init: GP14/GP15 pasan de salida en bajo a PWM
    cal = CAL_DEFAULT;
    gpio_init(6);    // reloj de los LEDs RGB en bajo: GP3 (MOSI del MCP2515) es también sus datos
    gpio_put(6, 0);
    gpio_set_dir(6, GPIO_OUT);
    mcp2515_init(MCP2515_PINS_ZUMO);
    can_ok = mcp2515_start();
    // Espera al monitor serial a lo más 3 s: sin cable USB (solo pilas) también arranca.
    for (int i = 0; i < 60 && !stdio_usb_connected(); i++) sleep_ms(50);
    sleep_ms(500);
    printf("\n--- Zumo: radio y alfa con reflectancia (%d lecturas por medicion) ---\n", N_READS);
    printf("# CAN %s | esquina blanca: %s\n", can_ok ? "OK" : "SIN RESPUESTA (switch en ON?)",
           isnan(corner.x) ? "no guardada (comando w)" : "guardada");
    cal_check();
    help();

    char line[32];
    int len = 0;
    while (true) {
        int ch = getchar_timeout_us(0);
        if (ch == '\r' || ch == '\n') {
            if (len) { line[len] = '\0'; run_command(line); len = 0; }
        } else if (ch >= 0 && len < (int)sizeof line - 1) {
            line[len++] = (char)ch;
        }
        if (button_a_is_pressed()) {
            while (button_a_is_pressed()) sleep_ms(10);
            yellow_led(1);
            run_measure(false, 0.0f, 0.0f);
            yellow_led(0);
        }
        if (button_b_is_pressed()) {
            wait_release_b();
            run_claro(B_A_LO_OSCURO);
        }
        sleep_ms(5);
    }
}
