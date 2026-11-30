// Ir a la zona más clara del degradado solo con los sensores de reflectancia.
//
// No necesita la tabla de calibración ni saber cuánto gira el Zumo: los sensores
// están ~4 cm adelante del centro de giro, así que al girar sobre su eje describen un
// círculo y leen más claro justo cuando el frente apunta hacia lo más claro.
//
// Cada paso:
//   1. Barrido: gira a la izquierda por pulsos cortos (más de una vuelta) y, quieto
//      después de cada pulso, lee la suma de los 5 sensores (girando, las orugas mecen el
//      chasis y la lectura brinca). La diferencia entre lo más oscuro y lo más claro del
//      barrido (amplitud) dice qué tanto cambia el gris alrededor.
//   2. Si la amplitud es casi cero, el piso ya es plano: llegó a lo más claro.
//   3. Alinear: sigue girando por pulsos hasta volver a lo más claro y, en cuanto se
//      oscurece, regresa un pulso. El Zumo queda mirando hacia lo más claro.
//   4. Avanza un tramo corto y compara (quieto, 32 lecturas) contra antes de avanzar.
//      Dos tramos seguidos sin aclararse = llegó (el gris ya no mejora).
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
    bool print_scan;                               // imprime cada muestra del barrido
} claro_hw_t;

typedef enum {
    CLARO_PLANO,        // el barrido ya no ve diferencia de gris: llegó
    CLARO_SIN_MEJORA,   // dos tramos sin aclararse: llegó
    CLARO_PARO,         // botón de paro
    CLARO_SIN_PISO,     // sensores sin descarga
    CLARO_MAX_PASOS,    // se acabaron los pasos sin llegar
} claro_result_t;

claro_result_t claro_run(const claro_hw_t *hw);
const char *claro_result_name(claro_result_t r);

#endif
