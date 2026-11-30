// Ir a la zona más clara del degradado solo con los sensores de reflectancia.
//
// Como una bacteria (quimiotaxis "corre y voltea"): solo compara el gris de dos lugares
// separados ~13 cm, siempre leyendo quieto. No usa la tabla de calibración ni α, ni
// necesita saber cuánto gira el Zumo.
//
//   1. Mide aquí (suma de los 5 sensores, 32 lecturas) y avanza un tramo.
//   2. Si allá está más claro, se queda y sigue en esa dirección.
//   3. Si no, regresa, gira ~70° y prueba otra dirección.
//   4. Si da más de una vuelta (6 intentos) sin que ninguna dirección aclare: llegó.
//
// Es el mismo código en el Zumo (../ZumoGrayLevel) y en la PC (make test, con un
// terreno y un Zumo simulados).
#ifndef CLARO_H
#define CLARO_H

#include <stdbool.h>
#include <stdint.h>

#define CLARO_SENSORS 5

typedef struct {
    // Promedio de n lecturas de los 5 sensores (µs). false = algún sensor no bajó
    // (Zumo levantado o fuera del tapete).
    bool (*read)(float t_us[CLARO_SENSORS], int n);
    void (*motors)(int32_t left, int32_t right);   // cuentas, −6000..6000
    uint32_t (*now_ms)(void);
    void (*wait_ms)(uint32_t ms);
    bool (*stop_requested)(void);                  // botón de paro
} claro_hw_t;

typedef enum {
    CLARO_SIN_MEJORA,   // ninguna dirección aclara: llegó
    CLARO_PARO,         // botón de paro
    CLARO_SIN_PISO,     // sensores sin descarga
    CLARO_MAX_PASOS,    // se acabaron los pasos sin llegar
} claro_result_t;

claro_result_t claro_run(const claro_hw_t *hw);
const char *claro_result_name(claro_result_t r);

#endif
