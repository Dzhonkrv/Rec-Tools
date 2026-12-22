# Grabadora Ligera

Grabadora de pantalla y juegos para Windows 10/11 (64 bits), escrita en C++. Es un solo `.exe`: no necesita FFmpeg, .NET ni instaladores.

> En desarrollo. La captura y la codificación todavía se están probando en equipos reales.

## Qué hace

- Graba a 30, 60 o 120 FPS en MP4 (H.264 o HEVC) y usa la tarjeta gráfica cuando está disponible.
- Controla por separado el volumen del juego, del resto del equipo y del micrófono, con pistas WAV opcionales.
- Permite elegir los atajos para iniciar y detener la grabación (de fábrica, F9).
- Se adapta si la resolución cambia mientras graba, y puede llenar la pantalla con resoluciones estiradas.
- Puede reducir el tamaño al terminar: compara cuadros con el original y solo lo reemplaza si la diferencia no se aprecia.

## Compilar

Necesitas [MinGW-w64](https://www.mingw-w64.org/) con `g++` en el PATH. Ejecuta `compilar.bat` y se creará `GrabadoraLigera.exe`.

## Archivos

| Archivo | Contenido |
| --- | --- |
| `main.cpp` | Ventana, controles, atajos y ajustes |
| `ui.h` | Dibujo con Direct2D y animaciones |
| `video.h` | Captura de pantalla (DXGI) y codificación (Media Foundation) |
| `audio.h` | Captura de sonido (WASAPI) |
| `compresor.h` | Reducción de tamaño y comprobación de calidad |
| `comun.h` | Utilidades compartidas |

## Limitaciones

- Si el PC se apaga mientras graba, ese video se pierde.
- Separar el sonido del juego requiere una versión reciente de Windows; si no se puede, "Equipo" graba todo el sonido.
