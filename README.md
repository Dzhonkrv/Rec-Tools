<p align="center">
  <img src="recursos/logo.svg" width="128" alt="Logo de Grabadora Ligera">
</p>

<h1 align="center">Grabadora Ligera</h1>

<p align="center">Graba tu pantalla y tus juegos en Windows con un solo <code>.exe</code>, sin instalar nada más.</p>

<p align="center">
  <img src="docs/captura.png" width="720" alt="Ventana de Grabadora Ligera">
</p>

> **En desarrollo.** La captura y la codificación todavía se están probando en equipos reales.

## Funciones

- **Video:** 30, 60 o 120 FPS en MP4 (H.264 o HEVC), con la tarjeta gráfica cuando está disponible.
- **Sonido:** volumen aparte para el juego, el resto del equipo y el micrófono, con pistas WAV opcionales.
- **Atajos:** eliges la tecla para iniciar y la tecla para detener. De fábrica, F9 hace las dos cosas.
- **Resoluciones estiradas:** se adapta si la resolución cambia mientras graba y puede llenar la pantalla.
- **Menos peso:** puede reducir el video al terminar. Compara cuadros con el original y solo lo reemplaza si la diferencia no se aprecia.

## Uso

1. Abre el juego y elígelo en **Juego abierto** si quieres controlar su volumen aparte.
2. Pulsa **F9** para empezar y otra vez para terminar.
3. El video queda en `Videos\Grabadora Ligera`.

Si el video va a tirones, usa la calidad **Ligera** o baja a 30 FPS.

## Compilar

Necesitas Windows 10/11 de 64 bits y [MinGW-w64](https://www.mingw-w64.org/), con `g++` y `windres` en el PATH.

```bat
git clone https://github.com/Dzhonkrv/Rec-Tools.git
cd Rec-Tools
compilar.bat
```

El programa queda en `build\GrabadoraLigera.exe`.

## Estructura

```text
Rec-Tools/
├── src/
│   ├── main.cpp      Ventana, controles, atajos y ajustes
│   ├── ui.h          Dibujo con Direct2D y animaciones
│   ├── video.h       Captura de pantalla (DXGI) y codificación (Media Foundation)
│   ├── audio.h       Captura de sonido (WASAPI)
│   ├── compresor.h   Reducción de tamaño y comprobación de calidad
│   └── comun.h       Utilidades compartidas
├── recursos/         Logo, icono y datos del .exe
├── docs/             Imágenes de este documento
└── compilar.bat
```

## Limitaciones

- Si el PC se apaga mientras graba, ese video se pierde.
- Separar el sonido del juego requiere una versión reciente de Windows. Si no se puede, "Equipo" graba todo el sonido.
