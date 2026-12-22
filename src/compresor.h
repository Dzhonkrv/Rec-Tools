// Reduce el tamaño de los videos ya grabados, en segundo plano.
// Prueba niveles de calidad en fragmentos, compara los cuadros con el original y solo
// reemplaza el archivo si el resultado se ve igual y pesa menos. Si algo falla, el original no se toca.
#pragma once
#include "video.h"
#include <cmath>
#include <condition_variable>
#include <deque>
#include <functional>

static const GUID kModoTasa = {0x1c0608e9, 0x370c, 0x4710, {0x8a, 0x58, 0xcb, 0x61, 0x81, 0xc4, 0x24, 0x23}};
static const GUID kCalidad = {0xfcbf57a3, 0x7ea5, 0x4b0c, {0x96, 0x44, 0x69, 0xb4, 0x0c, 0x39, 0xc3, 0x91}};
static const GUID kCalidadVsVel = {0x98332df8, 0x03cd, 0x476b, {0x89, 0xfa, 0x3f, 0x9e, 0x44, 0x2d, 0xec, 0x9f}};

static const wchar_t* const SUFIJO_TEMP = L".reduciendo";
static const UINT WM_COMP_ESTADO = WM_APP + 3;

struct Trabajo { std::wstring ruta; int ancho, alto, fps; bool hevc; };

inline long long PesoArchivo(const std::wstring& r) {
    WIN32_FILE_ATTRIBUTE_DATA d;
    if (!GetFileAttributesExW(r.c_str(), GetFileExInfoStandard, &d)) return 0;
    return ((long long)d.nFileSizeHigh << 32) | d.nFileSizeLow;
}

// Diferencia media entre dos imágenes de luz, en dB (más alto = más parecido).
inline double Parecido(const uint8_t* a, const uint8_t* b, size_t n) {
    unsigned long long s = 0;
    for (size_t i = 0; i < n; i++) { int d = (int)a[i] - b[i]; s += (unsigned)(d * d); }
    if (!s) return 60;
    return std::min(60.0, 10 * std::log10(255.0 * 255.0 * n / (double)s));
}

// Lee un video y entrega cuadros NV12 compactos, sin los bordes de relleno del decodificador.
class Lector {
public:
    Com<IMFSourceReader> r;
    DWORD iVideo = (DWORD)-1, iAudio = (DWORD)-1;
    int w, h;
    LONG paso = 0;

    void Abrir(const std::wstring& ruta, int ancho, int alto, bool audio) {
        w = ancho; h = alto;
        Exigir(MFCreateSourceReaderFromURL(ruta.c_str(), nullptr, r.put()), L"leer el video");
        for (DWORD i = 0; i < 16; i++) {
            Com<IMFMediaType> t; GUID g;
            if (FAILED(r->GetNativeMediaType(i, 0, t.put()))) break;
            if (FAILED(t->GetGUID(MF_MT_MAJOR_TYPE, &g))) continue;
            if (IsEqualGUID(g, MFMediaType_Video) && iVideo == (DWORD)-1) iVideo = i;
            if (IsEqualGUID(g, MFMediaType_Audio) && iAudio == (DWORD)-1) iAudio = i;
        }
        if (iVideo == (DWORD)-1) throw Fallo{L"El archivo no tiene video."};
        r->SetStreamSelection((DWORD)MF_SOURCE_READER_ALL_STREAMS, FALSE);
        r->SetStreamSelection(iVideo, TRUE);
        if (!audio) iAudio = (DWORD)-1;
        if (iAudio != (DWORD)-1) r->SetStreamSelection(iAudio, TRUE);
        Com<IMFMediaType> t;
        MFCreateMediaType(t.put());
        t->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        t->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12);
        Exigir(r->SetCurrentMediaType(iVideo, nullptr, t), L"decodificar el video en este Windows");
        LeerPaso();
    }
    void LeerPaso() {
        Com<IMFMediaType> t; UINT32 s = 0; UINT64 fs = 0;
        Exigir(r->GetCurrentMediaType(iVideo, t.put()), L"decodificar el video");
        paso = SUCCEEDED(t->GetUINT32(MF_MT_DEFAULT_STRIDE, &s)) ? (LONG)s : 0;
        if (paso <= 0) paso = SUCCEEDED(t->GetUINT64(MF_MT_FRAME_SIZE, &fs)) ? (LONG)(fs >> 32) : w;
        if (paso < w) throw Fallo{L"El video tiene un tamaño inesperado."};
    }
    long long Duracion() {
        PROPVARIANT v; PropVariantInit(&v);
        Exigir(r->GetPresentationAttribute((DWORD)MF_SOURCE_READER_MEDIASOURCE, MF_PD_DURATION, &v), L"leer la duración");
        long long d = (long long)v.uhVal.QuadPart;
        PropVariantClear(&v);
        return d;
    }
    void Ir(long long t) {
        PROPVARIANT v; PropVariantInit(&v);
        v.vt = VT_I8; v.hVal.QuadPart = t;
        Exigir(r->SetCurrentPosition(GUID_NULL, v), L"recorrer el video");
    }
    // Copia el cuadro a "dst" (w*h*3/2 bytes).
    void Copiar(IMFSample* m, uint8_t* dst) {
        Com<IMFMediaBuffer> b; BYTE* p; DWORD n;
        Exigir(m->ConvertToContiguousBuffer(b.put()), L"leer un cuadro");
        Exigir(b->Lock(&p, nullptr, &n), L"leer un cuadro");
        long long filas = (long long)n * 2 / 3 / paso;  // alto real, con relleno (1088 en vez de 1080)
        bool bien = filas >= h;
        if (bien) {
            for (int y = 0; y < h; y++) memcpy(dst + (size_t)y * w, p + (size_t)y * paso, w);
            const BYTE* uv = p + (size_t)filas * paso;
            for (int y = 0; y < h / 2; y++) memcpy(dst + (size_t)(h + y) * w, uv + (size_t)y * paso, w);
        }
        b->Unlock();
        if (!bien) throw Fallo{L"El video tiene un tamaño inesperado."};
    }
};

class Compresor {
public:
    std::atomic<bool> pausa{false};
    std::atomic<int> porcentaje{-1};   // -1 = sin trabajo

    void Iniciar(HWND v) { hwnd = v; hilo = std::thread([this] { Correr(); }); }
    void Agregar(const Trabajo& t) {
        { std::lock_guard<std::mutex> g(m); cola.push_back(t); pendientes++; }
        cv.notify_one();
    }
    bool Ocupado() const { return pendientes > 0; }
    std::wstring Resultado() { std::lock_guard<std::mutex> g(m); return resultado; }
    // Cancela sin tocar los originales. Si Windows no responde en 10 s, devuelve false.
    bool Cerrar() {
        cancelar = true; pausa = false;
        cv.notify_all();
        if (!hilo.joinable()) return true;
        if (WaitForSingleObject((HANDLE)terminado, 10000) != WAIT_OBJECT_0) { hilo.detach(); return false; }
        hilo.join();
        return true;
    }

private:
    struct Cancelado {};
    struct Muestra { long long n; std::vector<uint8_t> y; };
    struct Tramo { long long a, b; };

    HWND hwnd = nullptr;
    HANDLE terminado = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    std::thread hilo;
    std::mutex m;
    std::condition_variable cv;
    std::deque<Trabajo> cola;
    std::atomic<int> pendientes{0};
    std::atomic<bool> cancelar{false};
    std::wstring resultado, temp;
    int intento = 0;
    int ajusteCodificador = 0;   // 0 = calidad + modo lento, 1 = solo calidad, 2 = por tasa de bits

    void Avisar(int p) { if (porcentaje.exchange(p) != p) PostMessageW(hwnd, WM_COMP_ESTADO, 0, 0); }
    void Respirar() {
        while (pausa && !cancelar) Sleep(100);
        if (cancelar) throw Cancelado{};
    }

    void Correr() {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        MFStartup(MF_VERSION);
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_LOWEST);
        while (!cancelar) {
            Trabajo t;
            {
                std::unique_lock<std::mutex> g(m);
                cv.wait(g, [this] { return cancelar || !cola.empty(); });
                if (cancelar) break;
                t = cola.front(); cola.pop_front();
            }
            std::wstring texto;
            try { Avisar(0); texto = Reducir(t); }
            catch (const Fallo& f) { texto = L"No se redujo el tamaño: " + f.texto + L" El original quedó intacto."; }
            catch (const Cancelado&) {}
            catch (const std::exception&) { texto = L"No se redujo el tamaño por falta de memoria. El original quedó intacto."; }
            if (!temp.empty()) DeleteFileW(temp.c_str());
            { std::lock_guard<std::mutex> g(m); resultado = texto; }
            pendientes--;
            porcentaje = -1;
            PostMessageW(hwnd, WM_COMP_ESTADO, 1, 0);
        }
        MFShutdown();
        CoUninitialize();
        SetEvent(terminado);
    }

    static std::wstring MB(long long b) {
        wchar_t s[32]; _snwprintf(s, 32, b < 100000000 ? L"%.1f MB" : L"%.0f MB", b / 1048576.0); s[31] = 0;
        return s;
    }

    std::wstring Reducir(const Trabajo& t) {
        long long peso = PesoArchivo(t.ruta), dur;
        { Lector l; l.Abrir(t.ruta, t.ancho, t.alto, false); dur = l.Duracion(); }
        if (!peso || dur <= 0) throw Fallo{L"El video está vacío."};
        const long long SEG = 10000000;
        double bits = std::max(300000.0, peso * 8.0 / (dur / 1e7) - 192000);

        std::vector<Tramo> prueba;
        if (dur > 15 * SEG) for (int k : {20, 50, 80}) prueba.push_back({dur * k / 100, dur * k / 100 + 2 * SEG});
        const int calidades[] = {60, 70, 80, 90};
        const double partes[] = {0.45, 0.60, 0.75, 0.88};

        for (int i = 0; i < 4; i++) {
            if (!prueba.empty()) {
                Avisar(1 + i);
                if (!Intentar(t, prueba, dur, calidades[i], bits * partes[i], 0, 0)) continue;
            }
            if (!Intentar(t, {}, dur, calidades[i], bits * partes[i], 5, 94)) continue;
            long long nuevo = PesoArchivo(temp);
            if (nuevo <= 0 || nuevo > peso * 95 / 100) break;  // más calidad pesaría aún más
            Respirar();
            if (!MoveFileExW(temp.c_str(), t.ruta.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
                throw Fallo{L"El video está abierto en otro programa."};
            return L"Guardado y reducido: " + MB(peso) + L" → " + MB(nuevo) + L" (" + std::to_wstring((peso - nuevo) * 100 / peso) + L"% menos).";
        }
        return L"Guardado (" + MB(peso) + L"). No se redujo porque habría perdido calidad o apenas ahorraría espacio.";
    }

    // Codifica y comprueba. true = todos los cuadros están y se ven igual.
    bool Intentar(const Trabajo& t, const std::vector<Tramo>& tramos, long long dur, int q, double bits, int pIni, int pFin) {
        for (;; ajusteCodificador++) {
            std::vector<Muestra> muestras; long long cuadros = 0;
            int medio = pIni + (pFin - pIni) * 3 / 4;
            // Nombre nuevo en cada intento: un codificador que falla puede dejar el archivo anterior ocupado.
            if (!temp.empty()) DeleteFileW(temp.c_str());
            temp = t.ruta.substr(0, t.ruta.size() - 4) + SUFIJO_TEMP + std::to_wstring(++intento) + L".mp4";
            try { cuadros = Codificar(t, temp, tramos, dur, q, bits, muestras, pIni, medio); }
            catch (const Fallo&) { if (ajusteCodificador >= 2) throw; continue; }
            return Comprobar(t, temp, muestras, cuadros, medio, pFin);
        }
    }

    long long Codificar(const Trabajo& t, const std::wstring& salida, const std::vector<Tramo>& tramos, long long dur, int q, double bits,
                        std::vector<Muestra>& muestras, int pIni, int pFin) {
        const bool completo = tramos.empty();
        Lector l; l.Abrir(t.ruta, t.ancho, t.alto, completo);
        Com<IMFAttributes> at, enc; Com<IMFSinkWriter> esc;
        MFCreateAttributes(at.put(), 1);
        at->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, TRUE);
        Exigir(MFCreateSinkWriterFromURL(salida.c_str(), nullptr, at, esc.put()), L"crear el archivo reducido");

        Com<IMFMediaType> vo, vi; DWORD sv = 0, sa = 0;
        MFCreateMediaType(vo.put()); MFCreateMediaType(vi.put());
        Sesion::TipoVideo(vo, t.hevc ? MFVideoFormat_HEVC : MFVideoFormat_H264, t.ancho, t.alto, t.fps);
        vo->SetUINT32(MF_MT_AVG_BITRATE, (UINT32)std::min(bits, 120e6));
        if (!t.hevc) vo->SetUINT32(MF_MT_MPEG2_PROFILE, 100);
        Exigir(esc->AddStream(vo, &sv), L"preparar el codificador");
        Sesion::TipoVideo(vi, MFVideoFormat_NV12, t.ancho, t.alto, t.fps);
        vi->SetUINT32(MF_MT_DEFAULT_STRIDE, t.ancho);
        if (ajusteCodificador < 2) {
            MFCreateAttributes(enc.put(), 3);
            enc->SetUINT32(kModoTasa, 3 /* por calidad */);
            enc->SetUINT32(kCalidad, q);
            if (ajusteCodificador == 0) enc->SetUINT32(kCalidadVsVel, 100);
        }
        Exigir(esc->SetInputMediaType(sv, vi, enc), L"preparar el codificador");
        bool audio = l.iAudio != (DWORD)-1;
        if (audio) {  // el sonido se copia tal cual, sin volver a comprimirlo
            Com<IMFMediaType> ta;
            Exigir(l.r->GetNativeMediaType(l.iAudio, 0, ta.put()), L"leer el audio");
            Exigir(l.r->SetCurrentMediaType(l.iAudio, nullptr, ta), L"leer el audio");
            Exigir(esc->AddStream(ta, &sa), L"copiar el audio");
            Exigir(esc->SetInputMediaType(sa, ta, nullptr), L"copiar el audio");
        }
        Exigir(esc->BeginWriting(), L"crear el archivo reducido");

        const size_t luz = (size_t)t.ancho * t.alto, bytes = luz * 3 / 2;
        const long long total = completo ? std::max(1LL, dur * t.fps / 10000000) : (long long)tramos.size() * 2 * t.fps;
        const long long cada = std::max(1LL, total / 12);
        long long n = 0;
        size_t tramo = 0;
        if (!completo) l.Ir(tramos[0].a);
        bool finV = false, finA = !audio;
        while (!finV || !finA) {
            Respirar();
            DWORD idx = 0, fl = 0; LONGLONG ts = 0; Com<IMFSample> s;
            Exigir(l.r->ReadSample(completo ? (DWORD)MF_SOURCE_READER_ANY_STREAM : l.iVideo, 0, &idx, &fl, &ts, s.put()), L"leer el video");
            if (fl & MF_SOURCE_READERF_ERROR) throw Fallo{L"El video no se pudo leer completo."};
            bool esVideo = idx == l.iVideo;
            if (esVideo && (fl & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED)) l.LeerPaso();
            if (s && !esVideo) Exigir(esc->WriteSample(sa, s), L"copiar el audio");
            if (s && esVideo && (completo || (ts >= tramos[tramo].a && ts < tramos[tramo].b))) {
                Com<IMFMediaBuffer> b; Com<IMFSample> o; BYTE* p;
                Exigir(MFCreateMemoryBuffer((DWORD)bytes, b.put()), L"reservar memoria");
                Exigir(b->Lock(&p, nullptr, nullptr), L"reservar memoria");
                try { l.Copiar(s, p); } catch (...) { b->Unlock(); throw; }
                if (n % cada == cada / 2 && muestras.size() < 13) muestras.push_back({n, std::vector<uint8_t>(p, p + luz)});
                b->Unlock(); b->SetCurrentLength((DWORD)bytes);
                Exigir(MFCreateSample(o.put()), L"reservar memoria");
                o->AddBuffer(b);
                LONGLONG d = 10000000LL / t.fps;
                if (completo) s->GetSampleDuration(&d);
                o->SetSampleTime(completo ? ts : n * 10000000LL / t.fps);
                o->SetSampleDuration(d);
                Exigir(esc->WriteSample(sv, o), L"escribir el video (¿disco lleno?)");
                n++;
                if (completo) Avisar(pIni + (int)std::min<long long>(pFin - pIni, (pFin - pIni) * ts / dur));
            }
            bool eos = (fl & MF_SOURCE_READERF_ENDOFSTREAM) != 0;
            if (!completo && (eos || (s && ts >= tramos[tramo].b))) {
                if (++tramo >= tramos.size()) break;
                l.Ir(tramos[tramo].a);
            } else if (eos) {
                if (esVideo) { finV = true; esc->NotifyEndOfSegment(sv); }
                else { finA = true; esc->NotifyEndOfSegment(sa); }
            }
        }
        if (!n) throw Fallo{L"El video no tiene cuadros."};
        Exigir(esc->Finalize(), L"cerrar el archivo reducido");
        return n;
    }

    bool Comprobar(const Trabajo& t, const std::wstring& ruta, const std::vector<Muestra>& muestras, long long cuadros, int pIni, int pFin) {
        Lector l; l.Abrir(ruta, t.ancho, t.alto, false);
        const size_t luz = (size_t)t.ancho * t.alto;
        std::vector<uint8_t> tmp(luz * 3 / 2);
        long long n = 0; size_t k = 0;
        double suma = 0, peor = 99;
        for (;;) {
            Respirar();
            DWORD idx = 0, fl = 0; LONGLONG ts = 0; Com<IMFSample> s;
            Exigir(l.r->ReadSample(l.iVideo, 0, &idx, &fl, &ts, s.put()), L"comprobar el video reducido");
            if (fl & MF_SOURCE_READERF_ERROR) return false;
            if (fl & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) l.LeerPaso();
            if (s) {
                if (k < muestras.size() && muestras[k].n == n) {
                    l.Copiar(s, tmp.data());
                    double db = Parecido(muestras[k].y.data(), tmp.data(), luz);
                    suma += db; peor = std::min(peor, db); k++;
                }
                n++;
                if (pFin > pIni) Avisar(pIni + (int)std::min<long long>(pFin - pIni, (pFin - pIni) * n / std::max(1LL, cuadros)));
            }
            if (fl & MF_SOURCE_READERF_ENDOFSTREAM) break;
        }
        // Por encima de unos 40 dB la diferencia no se aprecia a simple vista.
        return std::llabs(n - cuadros) <= 1 && k == muestras.size() && k > 0 && suma / k >= 41 && peor >= 38;
    }
};
