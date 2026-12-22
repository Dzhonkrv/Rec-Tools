// Sesión de grabación: captura DXGI, conversión en la GPU y codificación con Media Foundation.
#pragma once
#include "audio.h"
#include <d3d11.h>
#include <d3d10.h>
#include <dxgi1_2.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mferror.h>
#include <mfreadwrite.h>
#include <mftransform.h>
#include <cstdio>

struct Pantalla { int adaptador, salida, ancho, alto; };

inline std::vector<Pantalla> ListarPantallas() {
    std::vector<Pantalla> v;
    Com<IDXGIFactory1> f;
    if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), (void**)f.put()))) return v;
    for (int a = 0;; a++) {
        Com<IDXGIAdapter1> ad;
        if (f->EnumAdapters1(a, ad.put()) != S_OK) break;
        for (int o = 0;; o++) {
            Com<IDXGIOutput> out;
            if (ad->EnumOutputs(o, out.put()) != S_OK) break;
            DXGI_OUTPUT_DESC d; out->GetDesc(&d);
            if (d.AttachedToDesktop)
                v.push_back({a, o, (int)(d.DesktopCoordinates.right - d.DesktopCoordinates.left), (int)(d.DesktopCoordinates.bottom - d.DesktopCoordinates.top)});
        }
    }
    return v;
}

struct Ajustes {
    Pantalla pantalla{0, 0, 0, 0};
    int fps = 60, calidad = 1;
    bool hevc = false, cursor = true, pistasSeparadas = false, llenar = true;
    std::wstring carpeta;
};

static const UINT WM_GRAB_INICIADA = WM_APP + 1, WM_GRAB_TERMINADA = WM_APP + 2;

// Dónde va la imagen dentro del video: llenándolo, o centrada con bordes negros sin deformarla.
inline RECT Encajar(int fw, int fh, int vw, int vh, bool llenar) {
    if (llenar || (long long)fw * vh == (long long)fh * vw) return {0, 0, vw, vh};
    int w = vw, h = (int)((long long)vw * fh / fw);
    if (h > vh) { h = vh; w = (int)((long long)vh * fw / fh); }
    w = std::max(2, w & ~1); h = std::max(2, h & ~1);
    int x = ((vw - w) / 2) & ~1, y = ((vh - h) / 2) & ~1;
    return {x, y, x + w, y + h};
}

// Resolución propia del monitor, aunque Windows o el juego estén usando otra.
inline bool ResolucionNativa(const wchar_t* nombre, int& w, int& h) {
    UINT32 np = 0, nm = 0;
    if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &np, &nm) != ERROR_SUCCESS) return false;
    std::vector<DISPLAYCONFIG_PATH_INFO> p(np); std::vector<DISPLAYCONFIG_MODE_INFO> m(nm);
    if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &np, p.data(), &nm, m.data(), nullptr) != ERROR_SUCCESS) return false;
    for (UINT32 i = 0; i < np; i++) {
        DISPLAYCONFIG_SOURCE_DEVICE_NAME s = {};
        s.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME; s.header.size = sizeof(s);
        s.header.adapterId = p[i].sourceInfo.adapterId; s.header.id = p[i].sourceInfo.id;
        if (DisplayConfigGetDeviceInfo(&s.header) != ERROR_SUCCESS || lstrcmpiW(s.viewGdiDeviceName, nombre)) continue;
        DISPLAYCONFIG_TARGET_PREFERRED_MODE t = {};
        t.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_PREFERRED_MODE; t.header.size = sizeof(t);
        t.header.adapterId = p[i].targetInfo.adapterId; t.header.id = p[i].targetInfo.id;
        if (DisplayConfigGetDeviceInfo(&t.header) != ERROR_SUCCESS || t.width < 640 || t.height < 480) return false;
        w = (int)t.width; h = (int)t.height;
        return true;
    }
    return false;
}

struct Fallo { std::wstring texto; };
inline void Exigir(HRESULT hr, const wchar_t* que) {
    if (FAILED(hr)) { wchar_t b[200]; wsprintfW(b, L"No se pudo %s (0x%08X).", que, (unsigned)hr); throw Fallo{b}; }
}

class Sesion {
public:
    Ajustes aj;
    std::vector<std::unique_ptr<Pista>> pistas;
    std::atomic<bool> parar{false};
    std::atomic<int> perdidos{0}, total{0};
    std::atomic<int> fuenteW{0}, fuenteH{0};   // resolución actual de la pantalla; puede cambiar grabando
    std::wstring mensaje, avisos, codificador, archivo;
    int ancho = 0, alto = 0;
    bool guardado = false;

    void Iniciar(HWND ventana) { hwnd = ventana; hilo = std::thread([this] { Correr(); }); }
    void Esperar() { if (hilo.joinable()) hilo.join(); }
    ~Sesion() { parar = true; Esperar(); }

private:
    HWND hwnd = nullptr;
    std::thread hilo, mezclador;
    std::atomic<bool> fin{false};
    std::atomic<long long> marcosFin{0};
    long long t0 = 0;
    int origenX = 0, origenY = 0;
    wchar_t nombrePantalla[32] = L"";
    long long proximoIntento = 0;
    DWORD sVideo = 0, sAudio = 0;
    bool hayAudio = false;

    Com<ID3D11Device> dev; Com<ID3D11DeviceContext> ctx;
    Com<IDXGIOutput1> salida; Com<IDXGIOutputDuplication> dup;
    Com<ID3D11Texture2D> ultimo, lienzo;
    Com<ID3D11VideoDevice> vdev; Com<ID3D11VideoContext> vctx;
    Com<ID3D11VideoProcessorEnumerator> venum; Com<ID3D11VideoProcessor> vproc;
    Com<ID3D11VideoProcessorInputView> vin;
    Com<IMFDXGIDeviceManager> gestor;
    Com<IMFVideoSampleAllocatorEx> bolsa;
    Com<IMFSinkWriter> escritor;
    std::mutex candadoEscritor;

    void Correr() {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        MFStartup(MF_VERSION);
        bool grabo = false;
        try {
            PrepararPantalla();
            PrepararAudio();
            PrepararArchivo();
            for (int i = 0; i < 50 && !tieneImagen; i++) { TomarPantalla(); Sleep(10); }
            t0 = Ticks();
            for (auto& p : pistas) p->Arrancar(t0);
            PostMessageW(hwnd, WM_GRAB_INICIADA, 0, 0);
            if (hayAudio) mezclador = std::thread([this] { Mezclar(); });
            grabo = true;
            Bucle();
        } catch (const Fallo& f) { mensaje = f.texto; }
        marcosFin = t0 ? (long long)((double)(Ticks() - t0) * RATE / TicksPerSecond()) : 0;
        for (auto& p : pistas) p->Detener();
        fin = true;
        if (mezclador.joinable()) mezclador.join();
        if (grabo && escritor) {
            HRESULT hr = escritor->Finalize();
            if (FAILED(hr)) { wchar_t b[120]; wsprintfW(b, L"No se pudo cerrar el video (0x%08X).", (unsigned)hr); mensaje = b; }
            else guardado = true;
            if (guardado && mensaje.empty()) mensaje = L"Guardado: " + archivo.substr(archivo.find_last_of(L'\\') + 1);
        }
        escritor.reset(); bolsa.reset(); gestor.reset(); vin.reset(); vproc.reset(); venum.reset(); vctx.reset(); vdev.reset();
        ultimo.reset(); lienzo.reset(); dup.reset(); salida.reset(); ctx.reset(); dev.reset();
        if (!grabo && !archivo.empty()) DeleteFileW(archivo.c_str());
        MFShutdown();
        CoUninitialize();
        PostMessageW(hwnd, WM_GRAB_TERMINADA, 0, 0);
    }

    void PrepararPantalla() {
        Com<IDXGIFactory1> f; Com<IDXGIAdapter1> ad; Com<IDXGIOutput> out;
        Exigir(CreateDXGIFactory1(__uuidof(IDXGIFactory1), (void**)f.put()), L"abrir la tarjeta gráfica");
        Exigir(f->EnumAdapters1(aj.pantalla.adaptador, ad.put()), L"abrir la tarjeta gráfica");
        Exigir(ad->EnumOutputs(aj.pantalla.salida, out.put()), L"encontrar la pantalla");
        DXGI_OUTPUT_DESC od; out->GetDesc(&od);
        lstrcpynW(nombrePantalla, od.DeviceName, 32);
        D3D_FEATURE_LEVEL niveles[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1};
        UINT fl = D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_VIDEO_SUPPORT;
        Exigir(D3D11CreateDevice(ad, D3D_DRIVER_TYPE_UNKNOWN, nullptr, fl, niveles, 3, D3D11_SDK_VERSION, dev.put(), nullptr, ctx.put()), L"iniciar Direct3D");
        Com<ID3D10Multithread> mt;
        Exigir(dev->QueryInterface(__uuidof(ID3D10Multithread), (void**)mt.put()), L"iniciar Direct3D");
        mt->SetMultithreadProtected(TRUE);
        Exigir(out->QueryInterface(__uuidof(IDXGIOutput1), (void**)salida.put()), L"capturar la pantalla");
        Exigir(salida->DuplicateOutput(dev, dup.put()), L"capturar la pantalla (cierra otras grabadoras)");
        DXGI_OUTDUPL_DESC dd; dup->GetDesc(&dd);
        int w = dd.ModeDesc.Width, h = dd.ModeDesc.Height, nw = 0, nh = 0;
        bool girada = dd.Rotation == DXGI_MODE_ROTATION_ROTATE90 || dd.Rotation == DXGI_MODE_ROTATION_ROTATE270;
        ancho = w & ~1; alto = h & ~1;
        // "Llenar la pantalla": el video sale a la resolución del monitor, como se ve al estirar el juego.
        if (aj.llenar && !girada && ResolucionNativa(nombrePantalla, nw, nh)) { ancho = nw & ~1; alto = nh & ~1; }
        Exigir(dev->QueryInterface(__uuidof(ID3D11VideoDevice), (void**)vdev.put()), L"usar el conversor de video");
        Exigir(ctx->QueryInterface(__uuidof(ID3D11VideoContext), (void**)vctx.put()), L"usar el conversor de video");
        AjustarFuente(w, h);

        UINT token = 0;
        Exigir(MFCreateDXGIDeviceManager(&token, gestor.put()), L"preparar el codificador");
        Exigir(gestor->ResetDevice(dev, token), L"preparar el codificador");
    }

    // Prepara la captura para una resolución de pantalla. Se repite si cambia mientras se graba;
    // el tamaño del video no cambia, solo cómo se escala la imagen.
    void AjustarFuente(int w, int h) {
        vin.reset(); vproc.reset(); venum.reset(); ultimo.reset(); lienzo.reset();
        D3D11_TEXTURE2D_DESC t = {};
        t.Width = w; t.Height = h; t.MipLevels = 1; t.ArraySize = 1;
        t.Format = DXGI_FORMAT_B8G8R8A8_UNORM; t.SampleDesc.Count = 1; t.Usage = D3D11_USAGE_DEFAULT;
        t.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        Exigir(dev->CreateTexture2D(&t, nullptr, ultimo.put()), L"reservar memoria de video");
        t.MiscFlags = D3D11_RESOURCE_MISC_GDI_COMPATIBLE;
        Exigir(dev->CreateTexture2D(&t, nullptr, lienzo.put()), L"reservar memoria de video");

        const bool escala = (w & ~1) != ancho || (h & ~1) != alto;
        D3D11_VIDEO_PROCESSOR_CONTENT_DESC cd = {};
        cd.InputFrameFormat = D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE;
        cd.InputWidth = w; cd.InputHeight = h; cd.OutputWidth = ancho; cd.OutputHeight = alto;
        cd.InputFrameRate = {(UINT)aj.fps, 1}; cd.OutputFrameRate = {(UINT)aj.fps, 1};
        cd.Usage = escala ? D3D11_VIDEO_USAGE_PLAYBACK_NORMAL : D3D11_VIDEO_USAGE_OPTIMAL_SPEED;
        Exigir(vdev->CreateVideoProcessorEnumerator(&cd, venum.put()), L"crear el conversor de video");
        Exigir(vdev->CreateVideoProcessor(venum, 0, vproc.put()), L"crear el conversor de video");
        D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC iv = {};
        iv.ViewDimension = D3D11_VPIV_DIMENSION_TEXTURE2D;
        Exigir(vdev->CreateVideoProcessorInputView(lienzo, venum, &iv, vin.put()), L"crear el conversor de video");
        RECT de = {0, 0, w & ~1, h & ~1}, todo = {0, 0, ancho, alto}, a = Encajar(w & ~1, h & ~1, ancho, alto, aj.llenar);
        vctx->VideoProcessorSetStreamSourceRect(vproc, 0, TRUE, &de);
        vctx->VideoProcessorSetStreamDestRect(vproc, 0, TRUE, &a);
        vctx->VideoProcessorSetOutputTargetRect(vproc, TRUE, &todo);
        vctx->VideoProcessorSetStreamAutoProcessingMode(vproc, 0, FALSE);   // sin "mejoras" de color del controlador
        D3D11_VIDEO_COLOR negro = {};
        negro.YCbCr.Y = 16 / 255.0f; negro.YCbCr.Cb = 0.5f; negro.YCbCr.Cr = 0.5f; negro.YCbCr.A = 1;
        vctx->VideoProcessorSetOutputBackgroundColor(vproc, TRUE, &negro);
        D3D11_VIDEO_PROCESSOR_COLOR_SPACE rgb = {}, yuv = {};
        yuv.YCbCr_Matrix = 1; yuv.Nominal_Range = D3D11_VIDEO_PROCESSOR_NOMINAL_RANGE_16_235;  // BT.709
        vctx->VideoProcessorSetStreamColorSpace(vproc, 0, &rgb);
        vctx->VideoProcessorSetOutputColorSpace(vproc, &yuv);

        // Posición de la pantalla en el modo actual, para colocar bien el cursor.
        DEVMODEW m = {}; m.dmSize = sizeof(m);
        if (EnumDisplaySettingsW(nombrePantalla, ENUM_CURRENT_SETTINGS, &m)) { origenX = m.dmPosition.x; origenY = m.dmPosition.y; }
        fuenteW = w; fuenteH = h;
    }

    // Vuelve a engancharse a la pantalla tras un cambio de modo. Conserva la última imagen mientras tanto.
    bool Reenganchar() {
        if (Ticks() < proximoIntento) return false;
        if (SUCCEEDED(salida->DuplicateOutput(dev, dup.put()))) return true;
        dup.reset();
        // Algunos controladores necesitan buscar la pantalla otra vez.
        Com<IDXGIDevice> d; Com<IDXGIAdapter> ad;
        if (SUCCEEDED(dev->QueryInterface(__uuidof(IDXGIDevice), (void**)d.put())) && SUCCEEDED(d->GetAdapter(ad.put()))) {
            for (UINT i = 0;; i++) {
                Com<IDXGIOutput> o; DXGI_OUTPUT_DESC od;
                if (ad->EnumOutputs(i, o.put()) != S_OK) break;
                if (FAILED(o->GetDesc(&od)) || lstrcmpiW(od.DeviceName, nombrePantalla)) continue;
                Com<IDXGIOutput1> nueva;
                if (SUCCEEDED(o->QueryInterface(__uuidof(IDXGIOutput1), (void**)nueva.put()))) std::swap(salida.p, nueva.p);
                if (SUCCEEDED(salida->DuplicateOutput(dev, dup.put()))) return true;
                dup.reset();
                break;
            }
        }
        proximoIntento = Ticks() + TicksPerSecond() / 10;   // sin insistir en cada cuadro
        return false;
    }

public:
    static void TipoVideo(IMFMediaType* t, const GUID& sub, int w, int h, int fps) {
        t->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        t->SetGUID(MF_MT_SUBTYPE, sub);
        t->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
        t->SetUINT64(MF_MT_FRAME_SIZE, ((UINT64)w << 32) | (UINT32)h);
        t->SetUINT64(MF_MT_FRAME_RATE, ((UINT64)fps << 32) | 1);
        t->SetUINT64(MF_MT_PIXEL_ASPECT_RATIO, ((UINT64)1 << 32) | 1);
        t->SetUINT32(MF_MT_YUV_MATRIX, MFVideoTransferMatrix_BT709);
        t->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, MFNominalRange_16_235);
    }

private:
    HRESULT CrearEscritor(bool hardware) {
        escritor.reset();
        Com<IMFAttributes> at;
        MFCreateAttributes(at.put(), 4);
        at->SetUnknown(MF_SINK_WRITER_D3D_MANAGER, gestor);
        at->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, hardware ? TRUE : FALSE);
        at->SetUINT32(MF_SINK_WRITER_DISABLE_THROTTLING, TRUE);
        HRESULT hr = MFCreateSinkWriterFromURL(archivo.c_str(), nullptr, at, escritor.put());
        if (FAILED(hr)) return hr;

        double bpp = aj.calidad == 0 ? 0.20 : aj.calidad == 1 ? 0.11 : 0.06;
        double bits = (double)ancho * alto * aj.fps * bpp * (aj.hevc ? 0.65 : 1.0);
        Com<IMFMediaType> vo, vi;
        MFCreateMediaType(vo.put()); MFCreateMediaType(vi.put());
        TipoVideo(vo, aj.hevc ? MFVideoFormat_HEVC : MFVideoFormat_H264, ancho, alto, aj.fps);
        vo->SetUINT32(MF_MT_AVG_BITRATE, (UINT32)std::min(bits, 120e6));
        if (!aj.hevc) vo->SetUINT32(MF_MT_MPEG2_PROFILE, 100);  // High
        hr = escritor->AddStream(vo, &sVideo);
        if (FAILED(hr)) return hr;
        TipoVideo(vi, MFVideoFormat_NV12, ancho, alto, aj.fps);
        hr = escritor->SetInputMediaType(sVideo, vi, nullptr);
        if (FAILED(hr)) return hr;

        if (hayAudio) {
            Com<IMFMediaType> ao, ai;
            MFCreateMediaType(ao.put()); MFCreateMediaType(ai.put());
            ao->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio); ao->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_AAC);
            ai->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio); ai->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
            for (IMFMediaType* t : {ao.p, ai.p}) {
                t->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
                t->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, RATE);
                t->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 2);
            }
            ao->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, 24000);
            ai->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, 4);
            ai->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, RATE * 4);
            hr = escritor->AddStream(ao, &sAudio);
            if (FAILED(hr)) return hr;
            hr = escritor->SetInputMediaType(sAudio, ai, nullptr);
            if (FAILED(hr)) return hr;
        }
        return escritor->BeginWriting();
    }

    void PrepararArchivo() {
        hayAudio = !pistas.empty();
        CreateDirectoryW(aj.carpeta.c_str(), nullptr);
        SYSTEMTIME s; GetLocalTime(&s);
        wchar_t n[80];
        wsprintfW(n, L"\\Grabacion %04d-%02d-%02d %02d-%02d-%02d.mp4", s.wYear, s.wMonth, s.wDay, s.wHour, s.wMinute, s.wSecond);
        archivo = aj.carpeta + n;
        HRESULT hr = CrearEscritor(true);
        bool hardware = SUCCEEDED(hr);
        if (!hardware) {
            escritor.reset();
            if (!DeleteFileW(archivo.c_str()) && GetLastError() != ERROR_FILE_NOT_FOUND) archivo.insert(archivo.size() - 4, L" b");
            hr = CrearEscritor(false);
        }
        if (FAILED(hr) && aj.hevc) throw Fallo{L"Tu PC no puede codificar HEVC. Elige el formato H.264."};
        Exigir(hr, L"crear el archivo MP4 (revisa la carpeta de destino)");

        codificador = L"procesador";
        Com<IMFTransform> mft;
        if (hardware && SUCCEEDED(escritor->GetServiceForStream(sVideo, GUID_NULL, __uuidof(IMFTransform), (void**)mft.put()))) {
            Com<IMFAttributes> a; UINT32 len = 0;
            if (SUCCEEDED(mft->GetAttributes(a.put())) && SUCCEEDED(a->GetStringLength(MFT_ENUM_HARDWARE_URL_Attribute, &len))) codificador = L"tarjeta gráfica";
        }

        Com<IMFMediaType> vi; Com<IMFAttributes> at;
        MFCreateMediaType(vi.put()); TipoVideo(vi, MFVideoFormat_NV12, ancho, alto, aj.fps);
        MFCreateAttributes(at.put(), 1);
        at->SetUINT32(MF_SA_D3D11_BINDFLAGS, D3D11_BIND_RENDER_TARGET);
        Exigir(MFCreateVideoSampleAllocatorEx(__uuidof(IMFVideoSampleAllocatorEx), (void**)bolsa.put()), L"reservar los cuadros");
        Exigir(bolsa->SetDirectXManager(gestor), L"reservar los cuadros");
        Exigir(bolsa->InitializeSampleAllocatorEx(4, 24, at, vi), L"reservar los cuadros");
    }

    void PrepararAudio() {
        for (size_t i = 0; i < pistas.size();) {
            Pista& p = *pistas[i];
            if (p.Iniciar()) { i++; continue; }
            p.Detener();
            // Windows antiguos no separan el sonido por programa: se graba todo el equipo.
            if (p.tipo == Fuente::MenosProceso) {
                p.tipo = Fuente::Equipo; p.error.clear(); p.Reiniciar();
                if (p.Iniciar()) { i++; continue; }
                p.Detener();
            }
            avisos += L"Sin audio de " + p.titulo + L" (" + p.error + L"). ";
            pistas.erase(pistas.begin() + i);
        }
    }

    void DibujarCursor() {
        CURSORINFO ci = {sizeof(ci)};
        if (!GetCursorInfo(&ci) || !(ci.flags & CURSOR_SHOWING)) return;
        ICONINFO ii;
        if (!GetIconInfo(ci.hCursor, &ii)) return;
        Com<IDXGISurface1> s; HDC dc;
        if (SUCCEEDED(lienzo->QueryInterface(__uuidof(IDXGISurface1), (void**)s.put())) && SUCCEEDED(s->GetDC(FALSE, &dc))) {
            DrawIconEx(dc, ci.ptScreenPos.x - origenX - (int)ii.xHotspot, ci.ptScreenPos.y - origenY - (int)ii.yHotspot, ci.hCursor, 0, 0, 0, nullptr, DI_NORMAL);
            s->ReleaseDC(nullptr);
        }
        if (ii.hbmColor) DeleteObject(ii.hbmColor);
        if (ii.hbmMask) DeleteObject(ii.hbmMask);
    }

    bool tieneImagen = false;
    void TomarPantalla() {
        if (!dup && !Reenganchar()) return;   // se pierde al cambiar de modo (pantalla completa, permisos de administrador)
        DXGI_OUTDUPL_FRAME_INFO info; Com<IDXGIResource> res;
        HRESULT hr = dup->AcquireNextFrame(0, &info, res.put());
        if (hr == DXGI_ERROR_WAIT_TIMEOUT) return;
        if (FAILED(hr)) { dup.reset(); return; }
        if (info.LastPresentTime.QuadPart != 0 || !tieneImagen) {
            Com<ID3D11Texture2D> tex;
            if (SUCCEEDED(res->QueryInterface(__uuidof(ID3D11Texture2D), (void**)tex.put()))) {
                D3D11_TEXTURE2D_DESC a, b; tex->GetDesc(&a); ultimo->GetDesc(&b);
                if (a.Width != b.Width || a.Height != b.Height) AjustarFuente(a.Width, a.Height);
                if (a.Format == b.Format) { ctx->CopyResource(ultimo, tex); tieneImagen = true; }
            }
        }
        dup->ReleaseFrame();
    }

    bool EscribirCuadro(long long n) {
        Com<IMFSample> muestra;
        if (FAILED(bolsa->AllocateSample(muestra.put()))) return false;  // el codificador va atrasado
        Com<IMFMediaBuffer> buf; Com<IMFDXGIBuffer> dx; Com<ID3D11Texture2D> tex;
        UINT indice = 0;
        Exigir(muestra->GetBufferByIndex(0, buf.put()), L"preparar un cuadro");
        Exigir(buf->QueryInterface(__uuidof(IMFDXGIBuffer), (void**)dx.put()), L"preparar un cuadro");
        Exigir(dx->GetResource(__uuidof(ID3D11Texture2D), (void**)tex.put()), L"preparar un cuadro");
        dx->GetSubresourceIndex(&indice);
        D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC od = {};
        D3D11_TEXTURE2D_DESC td; tex->GetDesc(&td);
        if (td.ArraySize > 1) { od.ViewDimension = D3D11_VPOV_DIMENSION_TEXTURE2DARRAY; od.Texture2DArray.FirstArraySlice = indice; od.Texture2DArray.ArraySize = 1; }
        else od.ViewDimension = D3D11_VPOV_DIMENSION_TEXTURE2D;
        Com<ID3D11VideoProcessorOutputView> vout;
        Exigir(vdev->CreateVideoProcessorOutputView(tex, venum, &od, vout.put()), L"convertir un cuadro");
        D3D11_VIDEO_PROCESSOR_STREAM st = {};
        st.Enable = TRUE; st.pInputSurface = vin;
        Exigir(vctx->VideoProcessorBlt(vproc, vout, 0, 1, &st), L"convertir un cuadro");
        Com<IMF2DBuffer> b2; DWORD largo = 0;
        if (SUCCEEDED(buf->QueryInterface(__uuidof(IMF2DBuffer), (void**)b2.put())) && SUCCEEDED(b2->GetContiguousLength(&largo))) buf->SetCurrentLength(largo);
        long long ini = n * 10000000LL / aj.fps, sig = (n + 1) * 10000000LL / aj.fps;
        muestra->SetSampleTime(ini);
        muestra->SetSampleDuration(sig - ini);
        std::lock_guard<std::mutex> g(candadoEscritor);
        Exigir(escritor->WriteSample(sVideo, muestra), L"escribir el video (¿disco lleno?)");
        return true;
    }

    // Ritmo constante: un cuadro por cada 1/fps, aunque la pantalla no cambie.
    void Bucle() {
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
        HANDLE reloj = CreateWaitableTimerExW(nullptr, nullptr, 0x00000002 /* alta resolución */, TIMER_ALL_ACCESS);
        if (!reloj) reloj = CreateWaitableTimerW(nullptr, FALSE, nullptr);
        const long long f = TicksPerSecond();
        long long n = 0;
        while (!parar) {
            long long falta = t0 + n * f / aj.fps - Ticks();
            if (falta > 0) {
                LARGE_INTEGER d; d.QuadPart = -(falta * 10000000LL / f);
                SetWaitableTimer(reloj, &d, 0, nullptr, nullptr, FALSE);
                WaitForSingleObject(reloj, 100);
            }
            long long ahora = (Ticks() - t0) * aj.fps / f;
            if (ahora > n) { perdidos += (int)(ahora - n); total += (int)(ahora - n); n = ahora; }
            TomarPantalla();
            ctx->CopyResource(lienzo, ultimo);
            if (aj.cursor) DibujarCursor();
            if (!EscribirCuadro(n)) perdidos++;
            total++; n++;
        }
        CloseHandle(reloj);
    }

    static void CabeceraWav(FILE* f, uint32_t bytes) {
        uint32_t riff = bytes + 36, fmtLen = 16, rate = RATE, bps = RATE * 4;
        uint16_t pcm = 1, canales = 2, bloque = 4, bits = 16;
        fseek(f, 0, SEEK_SET);
        fwrite("RIFF", 1, 4, f); fwrite(&riff, 4, 1, f); fwrite("WAVEfmt ", 1, 8, f); fwrite(&fmtLen, 4, 1, f);
        fwrite(&pcm, 2, 1, f); fwrite(&canales, 2, 1, f); fwrite(&rate, 4, 1, f); fwrite(&bps, 4, 1, f);
        fwrite(&bloque, 2, 1, f); fwrite(&bits, 2, 1, f); fwrite("data", 1, 4, f); fwrite(&bytes, 4, 1, f);
    }

    // Mezcla en vivo todas las pistas en el audio del MP4 (y opcionalmente un WAV por pista).
    void Mezclar() {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        const int N = 480;
        std::vector<FILE*> wavs;
        if (aj.pistasSeparadas)
            for (auto& p : pistas) {
                std::wstring ruta = archivo.substr(0, archivo.size() - 4) + L" - " + p->titulo + L".wav";
                FILE* w = _wfopen(ruta.c_str(), L"wb");
                if (w) CabeceraWav(w, 0);
                wavs.push_back(w);
            }
        long long pos = 0;
        std::vector<int16_t> uno(N * 2), mezcla(N * 2);
        std::vector<float> suma(N * 2);
        for (;;) {
            bool terminando = fin;
            long long disponible = terminando ? (long long)marcosFin : (long long)((double)(Ticks() - t0) * RATE / TicksPerSecond()) - RATE / 4;
            while (pos + N <= disponible) {
                std::fill(suma.begin(), suma.end(), 0.0f);
                for (size_t i = 0; i < pistas.size(); i++) {
                    pistas[i]->Leer(pos, N, uno.data());
                    float v = pistas[i]->volumen / 100.0f;
                    for (int k = 0; k < N * 2; k++) {
                        float x = uno[k] * v;
                        suma[k] += x;
                        uno[k] = (int16_t)std::max(-32768.0f, std::min(32767.0f, x));
                    }
                    if (i < wavs.size() && wavs[i]) fwrite(uno.data(), 4, N, wavs[i]);
                }
                for (int k = 0; k < N * 2; k++) mezcla[k] = (int16_t)std::max(-32768.0f, std::min(32767.0f, suma[k]));
                Com<IMFMediaBuffer> buf; Com<IMFSample> m; BYTE* d;
                if (SUCCEEDED(MFCreateMemoryBuffer(N * 4, buf.put())) && SUCCEEDED(buf->Lock(&d, nullptr, nullptr))) {
                    memcpy(d, mezcla.data(), N * 4);
                    buf->Unlock(); buf->SetCurrentLength(N * 4);
                    MFCreateSample(m.put()); m->AddBuffer(buf);
                    m->SetSampleTime(pos * 10000000LL / RATE);
                    m->SetSampleDuration(N * 10000000LL / RATE);
                    std::lock_guard<std::mutex> g(candadoEscritor);
                    escritor->WriteSample(sAudio, m);
                }
                pos += N;
            }
            if (terminando) break;
            Sleep(10);
        }
        for (FILE* w : wavs)
            if (w) { fseek(w, 0, SEEK_END); uint32_t b = (uint32_t)(_ftelli64(w) - 44); CabeceraWav(w, b); fclose(w); }
        CoUninitialize();
    }
};
