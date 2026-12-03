# /// script
# requires-python = ">=3.10"
# dependencies = ["matplotlib", "numpy"]
# ///
"""Figuras del módulo DSP a partir de los CSV del banco (make graficas).

Con un log serial de la Pico como argumento (uv run graficas.py log.txt), grafica en su
lugar el volcado de la tecla f (líneas F,k,hz,cruda_db,fir_db,iir_db) -> figuras/<nombre del log>.png.

Solo grafica: los coeficientes, las respuestas, los espectros y las tasas de acierto
los calcula banco.c con el mismo tonos.c de la Pico 2 W. numpy.roots se usa solo para
dibujar los ceros del FIR (diagnóstico), no para diseñar nada.
"""
import csv
import sys
from pathlib import Path

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt
import numpy as np

AQUI = Path(__file__).parent
FIG = AQUI / "figuras"
TONOS = (1250, 1750)
COLOR = {"sin_filtro": "#888888", "fir": "#1f77b4", "iir": "#d62728"}


def leer(nombre):
    with open(AQUI / nombre, newline="") as f:
        filas = list(csv.DictReader(f))
    return {k: np.array([float(r[k]) for r in filas]) for k in filas[0]}


def marcar_tonos(ax):
    for t in TONOS:
        ax.axvline(t, color="k", lw=0.6, ls=":")
    ax.axvline(sum(TONOS) / 2, color="#999", lw=0.6, ls="--")


def respuesta():
    r = leer("respuesta.csv")
    fig, ax = plt.subplots(figsize=(8, 4))
    ax.plot(r["hz"], r["fir_db"], color=COLOR["fir"], label="FIR multibanda (Hamming, M = 256)")
    ax.plot(r["hz"], r["iir_db"], color=COLOR["iir"], label="Banco IIR (Butterworth N = 4, bilineal)")
    marcar_tonos(ax)
    ax.set(xlim=(0, 4000), ylim=(-100, 5), xlabel="Frecuencia (Hz)", ylabel="|H| (dB)",
           title="Respuesta en frecuencia de los filtros")
    ax.grid(alpha=0.3)
    ax.legend(loc="lower right")
    fig.tight_layout()
    fig.savefig(FIG / "respuesta_filtros.png", dpi=150)


def polos_ceros():
    h = leer("coef_fir.csv")["h"]
    iir = leer("coef_iir.csv")
    fig, axs = plt.subplots(1, 2, figsize=(10, 5))
    t = np.linspace(0, 2 * np.pi, 400)
    for ax in axs:
        ax.plot(np.cos(t), np.sin(t), color="#999", lw=0.8)
        ax.set_aspect("equal")
        ax.axhline(0, color="#ccc", lw=0.5)
        ax.axvline(0, color="#ccc", lw=0.5)
        ax.set(xlabel="Re(z)", ylabel="Im(z)")
    z = np.roots(h)
    axs[0].plot(z.real, z.imag, "o", mfc="none", color=COLOR["fir"], ms=4)
    axs[0].set(xlim=(-1.6, 1.6), ylim=(-1.6, 1.6),
               title=f"FIR: {len(z)} ceros, polos en z = 0 (orden {len(z)})")
    for tono, color in zip(TONOS, ("#d62728", "#2ca02c")):
        m = iir["tono_hz"] == tono
        re, im = iir["polo_re"][m], iir["polo_im"][m]
        axs[1].plot(np.r_[re, re], np.r_[im, -im], "x", color=color, ms=7, label=f"polos {tono} Hz")
    n = int(len(iir["tono_hz"]) / len(TONOS))
    axs[1].plot([1, -1], [0, 0], "o", mfc="none", color="k", ms=9, label=f"ceros de cada rama: z = 1 y z = -1 (orden {n})")
    axs[1].set(xlim=(-1.2, 1.2), ylim=(-1.2, 1.2),
               title=f"Banco IIR: |p| máx = {iir['polo_abs'].max():.4f} < 1")
    axs[1].legend(loc="lower left", fontsize=8)
    fig.tight_layout()
    fig.savefig(FIG / "polos_ceros.png", dpi=150)


def espectro():
    e = leer("espectro.csv")
    ref = e["contaminada_db"].max()
    fig, ax = plt.subplots(figsize=(8, 4.5))
    ax.plot(e["hz"], e["contaminada_db"] - ref, color=COLOR["sin_filtro"],
            label="Contaminada (AWGN + factory1 + volvo, SNR 0 dB)")
    ax.plot(e["hz"], e["fir_db"] - ref, color=COLOR["fir"], label="Salida FIR")
    ax.plot(e["hz"], e["iir_db"] - ref, color=COLOR["iir"], label="Salida IIR")
    marcar_tonos(ax)
    ax.set(xlim=(0, 4000), ylim=(-110, 5), xlabel="Frecuencia (Hz)", ylabel="Magnitud (dB)",
           title="FFT antes y después del filtro (tono de 1250 Hz)")
    ax.grid(alpha=0.3)
    ax.legend(loc="upper right", fontsize=8)
    fig.tight_layout()
    fig.savefig(FIG / "espectro_antes_despues.png", dpi=150)


def estres():
    s = leer("estres.csv")
    fig, ax = plt.subplots(figsize=(8, 4.5))
    for k, nombre in (("sin_filtro", "Sin filtro"), ("fir", "FIR"), ("iir", "IIR")):
        ax.plot(s["snr_db"], s[f"acierto_{k}"], "o-", color=COLOR[k], label=nombre)
    ax.set(xlabel="SNR de entrada (dB)", ylabel="Comandos correctos (%)", ylim=(-3, 103),
           title="Curva de estrés: AWGN + factory1 + volvo")
    ax.invert_xaxis()
    ax.grid(alpha=0.3)
    ax.legend()
    fig.tight_layout()
    fig.savefig(FIG / "curva_estres_snr.png", dpi=150)


def coeficientes():
    h = leer("coef_fir.csv")
    fig, ax = plt.subplots(figsize=(8, 3))
    ax.plot(h["n"], h["h"], color=COLOR["fir"], lw=0.8)
    ax.axvline(128, color="#999", lw=0.6, ls="--")
    ax.set(xlabel="n", ylabel="h[n]", title="Respuesta al impulso del FIR (simétrica en n = M/2 = 128)")
    ax.grid(alpha=0.3)
    fig.tight_layout()
    fig.savefig(FIG / "fir_h.png", dpi=150)


def fft_pico(log):
    filas = [l.strip().split(",") for l in Path(log).read_text(errors="replace").splitlines()
             if l.startswith("F,") and l.count(",") == 5]
    d = np.array([[float(v) for v in f[2:]] for f in filas])
    fig, ax = plt.subplots(figsize=(8, 4.5))
    ax.plot(d[:, 0], d[:, 1], color=COLOR["sin_filtro"], label="Micrófono (crudo)")
    ax.plot(d[:, 0], d[:, 2], color=COLOR["fir"], label="Salida FIR")
    ax.plot(d[:, 0], d[:, 3], color=COLOR["iir"], label="Salida IIR")
    marcar_tonos(ax)
    ax.set(xlim=(0, 8000), xlabel="Frecuencia (Hz)", ylabel="dB (escala completa del ADC)",
           title="FFT medida en la Pico 2 W (512 muestras, Hann)")
    ax.grid(alpha=0.3)
    ax.legend(loc="upper right", fontsize=8)
    fig.tight_layout()
    fig.savefig(FIG / f"{Path(log).stem}.png", dpi=150)


NOMBRE = {"sin_filtro": "Sin filtro", "fir": "FIR multibanda", "iir": "Banco IIR"}
SNRS = (-5, 0, 5, 10)


def espectros_snr():
    """FFT contaminada vs. FIR vs. IIR a -5, 0, 5 y 10 dB (tono de 1250 Hz)."""
    with open(AQUI / "espectros_snr.csv", newline="") as f:
        filas = [r for r in csv.DictReader(f) if r["tono_hz"] == "1250"]
    fig, ejes = plt.subplots(2, 2, figsize=(7.2, 4.6), sharex=True, sharey=True)
    for ax, snr in zip(ejes.flat, SNRS):
        rr = [r for r in filas if float(r["snr_db"]) == snr and float(r["hz"]) <= 3000]
        hz = [float(r["hz"]) for r in rr]
        for col, k, nombre in (("contaminada_db", "sin_filtro", "Contaminada (sin filtro)"),
                               ("fir_db", "fir", NOMBRE["fir"]), ("iir_db", "iir", NOMBRE["iir"])):
            ax.plot(hz, [float(r[col]) for r in rr], color=COLOR[k], lw=1.2, label=nombre)
        marcar_tonos(ax)
        ax.axvspan(1400, 1600, color="#eeeeee", zorder=0)
        ax.set_title(f"SNR de entrada {snr:+d} dB" if snr else "SNR de entrada 0 dB", fontsize=9)
        ax.set_ylim(-110, 30)
        ax.grid(alpha=0.3)
    for ax in ejes[1]:
        ax.set_xlabel("Frecuencia (Hz)")
    for ax in ejes[:, 0]:
        ax.set_ylabel("Magnitud (dB)")
    fig.legend(*ejes[0, 0].get_legend_handles_labels(), loc="upper center", ncol=3, frameon=False)
    fig.tight_layout(rect=(0, 0, 1, 0.94))
    fig.savefig(FIG / "espectros_snr.png", dpi=200)


def snr():
    """SNR a la salida del filtro y aciertos a -5, 0, 5 y 10 dB."""
    with open(AQUI / "snr.csv", newline="") as f:
        filas = list(csv.DictReader(f))
    fig, (a1, a2) = plt.subplots(1, 2, figsize=(7.2, 2.9))
    ancho = 1.2
    for i, k in enumerate(("sin_filtro", "fir", "iir")):
        rr = [r for r in filas if r["canal"] == k]
        a1.plot(SNRS, [float(r["snr_salida_db"]) for r in rr], "o-", color=COLOR[k], lw=2, label=NOMBRE[k])
        x = [s + (i - 1) * (ancho + 0.15) for s in SNRS]
        y = [float(r["acierto_pct"]) for r in rr]
        a2.bar(x, y, width=ancho, color=COLOR[k], zorder=3)
        for xi, yi in zip(x, y):
            if yi < 100:
                a2.text(xi, yi + 2, f"{yi:.0f}", ha="center", fontsize=7.5)
    a1.axhline(0, color="k", lw=0.8, ls="--")
    a1.text(10, -1, "mínimo de validación (0 dB)", ha="right", va="top", fontsize=7.5, color="#555")
    a1.set(xticks=SNRS, xlabel="SNR de entrada (dB)", ylabel="SNR a la salida del filtro (dB)")
    a1.set_title("a) SNR después del filtro", fontsize=9)
    a2.set(xticks=SNRS, xlabel="SNR de entrada (dB)", ylabel="Comandos correctos (%)", ylim=(0, 108))
    a2.set_title("b) Detección correcta", fontsize=9)
    for ax in (a1, a2):
        ax.grid(alpha=0.3)
    fig.legend(*a1.get_legend_handles_labels(), loc="upper center", ncol=3, frameon=False)
    fig.tight_layout(rect=(0, 0, 1, 0.9))
    fig.savefig(FIG / "snr_salida_aciertos.png", dpi=200)


if __name__ == "__main__":
    FIG.mkdir(exist_ok=True)
    if len(sys.argv) > 1:
        fft_pico(sys.argv[1])
    else:
        for f in (respuesta, polos_ceros, espectro, estres, coeficientes, espectros_snr, snr):
            f()
    print(f"figuras en {FIG}")
