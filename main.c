
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "picornt.h"

#define WIDTH 640
#define HEIGHT 480
#define MAX_DETECTIONS 1024
#define FACE_SIZE 64
#define TEMPLATE_FILE "face_template.dat"
#define RECOGNITION_THRESHOLD 28.0f
#define STABLE_FRAMES 2

static unsigned char *frame = NULL;
static unsigned char *gray_frame = NULL;
static unsigned char *rgb_frame = NULL;
static float detections[MAX_DETECTIONS * 4];
static int detection_count = 0;

/* Keep detections that persist across consecutive frames. */
static float previous_detections[MAX_DETECTIONS * 4];
static int previous_detection_count = 0;
static int previous_hits[MAX_DETECTIONS];
static float stable_detections[MAX_DETECTIONS * 4];
static int stable_detection_count = 0;
static HANDLE ffmpeg_process = NULL;
static HANDLE ffmpeg_stdout_read = NULL;
static HBITMAP dib = NULL;

static unsigned char *cascade = NULL;
static size_t cascade_size = 0;

/* Simple face-recognition template. */
static unsigned char face_template[FACE_SIZE * FACE_SIZE];
static int template_loaded = 0;
static int recognition_enabled = 0;
static int enroll_requested = 0;
static int enroll_frames = 0;
static char recognition_label[64] = "Unknown";

static int extract_face_template(unsigned char *gray, float *det, unsigned char *out)
// gray = The entire 640×480 grayscale camera image
//det = 1D array Information about where the detected face 
// out = where we will store extracted pixels
{
    int cx, cy, size;
    int x0, y0;
    int y, x;

    // Used to calculate the average brightness of the face
    long sum = 0;

    // Used to calculate the variance/standard deviation
    long sum_sq = 0;

    // Total number of pixels in the 64x64 face
    int count = FACE_SIZE * FACE_SIZE;

    // Get face position and size from PICO detection
    cx = (int)det[1];      // Face center X
    cy = (int)det[0];      // Face center Y
    size = (int)det[2];    // Face size

    // If the detected face has an invalid size, extraction fails
    if (size <= 0) return 0;

    // Calculate the top-left corner of the detected face
    x0 = cx - size / 2;
    y0 = cy - size / 2;

    /*
     * Crop the detected face from the original image
     * and resize it to a fixed 64x64 image.
     */
    for (y = 0; y < FACE_SIZE; ++y) {

        // Find the corresponding Y coordinate in the original image
        int sy = y0 + (y * size) / FACE_SIZE;

        // Keep the coordinate inside the image boundaries
        if (sy < 0) sy = 0;
        if (sy >= HEIGHT) sy = HEIGHT - 1;

        for (x = 0; x < FACE_SIZE; ++x) {

            // Find the corresponding X coordinate in the original image
            int sx = x0 + (x * size) / FACE_SIZE;

            unsigned char pixel;

            // Keep the coordinate inside the image boundaries
            if (sx < 0) sx = 0;
            if (sx >= WIDTH) sx = WIDTH - 1;

            // Get the grayscale pixel from the original 640x480 image
            pixel = gray[sy * WIDTH + sx];

            // Store that pixel in our 64x64 face image
            out[y * FACE_SIZE + x] = pixel;

            // Add pixel value for calculating average brightness
            sum += pixel;

            // Add squared pixel value for calculating variance
            sum_sq += (long)pixel * pixel;
        }
    }

    /*
     * Normalize brightness so that the face is less affected
     * by changes in room/camera lighting.
     */
    {
        // Calculate average brightness of the extracted face
        float mean = (float)sum / (float)count;

        // Calculate how much the pixel values vary around the mean
        float variance =
            (float)sum_sq / (float)count - mean * mean;

        // Calculate standard deviation.
        // Use 1 instead of a very small value to avoid division by zero.
        float stddev =
            variance > 1.0f ? (float)sqrt(variance) : 1.0f;

        // Normalize every pixel in the 64x64 face
        for (y = 0; y < FACE_SIZE; ++y) {
            for (x = 0; x < FACE_SIZE; ++x) {

                // Shift the pixel relative to the average
                // and scale it using the standard deviation
                float normalized =
                    ((float)out[y * FACE_SIZE + x] - mean) / stddev;

                // Convert the normalized value back to approximately 0-255
                normalized = normalized * 32.0f + 128.0f;

                // Keep the value within valid unsigned-char pixel range
                if (normalized < 0.0f)
                    normalized = 0.0f;

                if (normalized > 255.0f)
                    normalized = 255.0f;

                // Store the normalized pixel back into the face image
                out[y * FACE_SIZE + x] = (unsigned char)normalized;
            }
        }
    }

    // 1 means face extraction was successful
    return 1;
}

static int save_template(void)
{
    FILE *f = fopen(TEMPLATE_FILE, "wb");
    if (!f) return 0;
    if (fwrite(face_template, 1, sizeof(face_template), f) != sizeof(face_template)) {
        fclose(f);
        return 0;
    }
    fclose(f);
    return 1;
}

static int load_template(void)
{
    FILE *f = fopen(TEMPLATE_FILE, "rb");
    if (!f) return 0;
    if (fread(face_template, 1, sizeof(face_template), f) != sizeof(face_template)) {
        fclose(f);
        return 0;
    }
    fclose(f);
    return 1;
}

static float detection_iou(const float *a, const float *b)
{
    float ar = a[0], ac = a[1], as = a[2];
    float br = b[0], bc = b[1], bs = b[2];
    float ax1 = ac - as / 2.0f, ay1 = ar - as / 2.0f;
    float ax2 = ac + as / 2.0f, ay2 = ar + as / 2.0f;
    float bx1 = bc - bs / 2.0f, by1 = br - bs / 2.0f;
    float bx2 = bc + bs / 2.0f, by2 = br + bs / 2.0f;
    float ix1 = ax1 > bx1 ? ax1 : bx1;
    float iy1 = ay1 > by1 ? ay1 : by1;
    float ix2 = ax2 < bx2 ? ax2 : bx2;
    float iy2 = ay2 < by2 ? ay2 : by2;
    float iw = ix2 - ix1;
    float ih = iy2 - iy1;
    float inter, area_a, area_b;

    if (iw <= 0.0f || ih <= 0.0f)
        return 0.0f;

    inter = iw * ih;
    area_a = as * as;
    area_b = bs * bs;
    return inter / (area_a + area_b - inter);
}

static int stabilize_detections(float *current, int current_count)
{
    int i, j;
    int stable_count = 0;

    for (i = 0; i < current_count; ++i) {
        int best = -1;
        float best_iou = 0.0f;

        for (j = 0; j < previous_detection_count; ++j) {
            float overlap = detection_iou(&current[i * 4],
                                          &previous_detections[j * 4]);
            if (overlap > best_iou) {
                best_iou = overlap;
                best = j;
            }
        }

        if (best >= 0 && best_iou >= 0.40f)
            previous_hits[i] = previous_hits[best] + 1;
        else
            previous_hits[i] = 1;

        if (previous_hits[i] > STABLE_FRAMES)
            previous_hits[i] = STABLE_FRAMES;

        if (previous_hits[i] >= STABLE_FRAMES) {
            memcpy(&stable_detections[stable_count * 4],
                   &current[i * 4], sizeof(float) * 4);
            stable_count++;
            if (stable_count >= MAX_DETECTIONS)
                break;
        }
    }

    memcpy(previous_detections, current,
           (size_t)current_count * 4 * sizeof(float));
    previous_detection_count = current_count;

    return stable_count;
}

static float compare_faces(const unsigned char *a, const unsigned char *b)
{
    // Stores the total difference between all corresponding pixels
    long total = 0;

    int i;

    // Compare all 4096 pixels of the two 64x64 face images
    for (i = 0; i < FACE_SIZE * FACE_SIZE; ++i) {

        // Find the difference between the corresponding pixels
        int d = (int)a[i] - (int)b[i];

        // Convert a negative difference into a positive difference
        // because we only care about how different the pixels are
        if (d < 0) d = -d;

        // Add this pixel's difference to the total
        total += d;
    }

    // Calculate and return the average pixel difference
    // Smaller value = faces are more similar
    return (float)total / (float)(FACE_SIZE * FACE_SIZE);
}

static void die(const char *msg)
{
    fprintf(stderr, "ERROR: %s\n", msg);
    exit(EXIT_FAILURE);
}

static int read_all(HANDLE h, void *buf, DWORD bytes)
{
    unsigned char *p = (unsigned char *)buf;
    DWORD total = 0;
    while (total < bytes) {
        DWORD got = 0;
        if (!ReadFile(h, p + total, bytes - total, &got, NULL) || got == 0)
            return 0;
        total += got;
    }
    return 1;
}

static unsigned char *load_file(const char *path, size_t *size_out)
{
    FILE *f = fopen(path, "rb");
    unsigned char *data;
    long size;

    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return NULL; }
    size = ftell(f);
    if (size <= 0) { fclose(f); return NULL; }
    rewind(f);

    data = (unsigned char *)malloc((size_t)size);
    if (!data) { fclose(f); return NULL; }

    if (fread(data, 1, (size_t)size, f) != (size_t)size) {
        free(data);
        fclose(f);
        return NULL;
    }

    fclose(f);
    *size_out = (size_t)size;
    return data;
}

static void build_command(char *cmd, size_t n, const char *camera)
{
    snprintf(cmd, n,
        "ffmpeg -hide_banner -loglevel error "
        "-f dshow "
        "-video_size 640x480 "
        "-framerate 30 "
        "-pixel_format yuyv422 "
        "-i video=\"%s\" "
        "-f rawvideo "
        "-pix_fmt yuyv422 "
        "-",
        camera);
}

static int start_ffmpeg(const char *camera)
{
    SECURITY_ATTRIBUTES sa;
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    char cmd[2048];

    ZeroMemory(&sa, sizeof(sa));
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;

    {
        HANDLE child_stdout = NULL;

        if (!CreatePipe(&ffmpeg_stdout_read, &child_stdout, &sa, 0))
            return 0;

        if (!SetHandleInformation(ffmpeg_stdout_read, HANDLE_FLAG_INHERIT, 0)) {
            CloseHandle(ffmpeg_stdout_read);
            CloseHandle(child_stdout);
            ffmpeg_stdout_read = NULL;
            return 0;
        }

        ZeroMemory(&si, sizeof(si));
        si.cb = sizeof(si);
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdOutput = child_stdout;
        si.hStdError = GetStdHandle(STD_ERROR_HANDLE);
        si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);

        build_command(cmd, sizeof(cmd), camera);

        ZeroMemory(&pi, sizeof(pi));

        if (!CreateProcessA(
                NULL, cmd, NULL, NULL, TRUE,
                CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) {
            CloseHandle(ffmpeg_stdout_read);
            CloseHandle(child_stdout);
            ffmpeg_stdout_read = NULL;
            return 0;
        }

        ffmpeg_process = pi.hProcess;
        CloseHandle(pi.hThread);
        CloseHandle(child_stdout);
    }

    return 1;
}

static void stop_ffmpeg(void)
{
    if (ffmpeg_process) {
        TerminateProcess(ffmpeg_process, 0);
        WaitForSingleObject(ffmpeg_process, 1000);
        CloseHandle(ffmpeg_process);
        ffmpeg_process = NULL;
    }

    if (ffmpeg_stdout_read) {
        CloseHandle(ffmpeg_stdout_read);
        ffmpeg_stdout_read = NULL;
    }
}

typedef struct {
    BITMAPINFOHEADER header;
    RGBQUAD colors[256];
} GRAY_BMI;

static void draw_frame(HDC hdc, RECT *client)
{
    BITMAPINFO bmi;
    int i;

    ZeroMemory(&bmi, sizeof(bmi));
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = WIDTH;
    bmi.bmiHeader.biHeight = -HEIGHT;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 24;
    bmi.bmiHeader.biCompression = BI_RGB;

    StretchDIBits(
        hdc, 0, 0, client->right, client->bottom,
        0, 0, WIDTH, HEIGHT, rgb_frame, &bmi,
        DIB_RGB_COLORS, SRCCOPY);

    {
        HPEN pen = CreatePen(PS_SOLID, 3, RGB(0, 255, 0));
        HGDIOBJ old_pen = SelectObject(hdc, pen);
        HGDIOBJ old_brush = SelectObject(hdc, GetStockObject(HOLLOW_BRUSH));

        for (i = 0; i < detection_count; ++i) {
            float r = detections[i * 4 + 0];
            float c = detections[i * 4 + 1];
            float s = detections[i * 4 + 2];

            int x1 = (int)(c - s / 2.0f);
            int y1 = (int)(r - s / 2.0f);
            int x2 = (int)(c + s / 2.0f);
            int y2 = (int)(r + s / 2.0f);

            x1 = x1 * client->right / WIDTH;
            x2 = x2 * client->right / WIDTH;
            y1 = y1 * client->bottom / HEIGHT;
            y2 = y2 * client->bottom / HEIGHT;

            Rectangle(hdc, x1, y1, x2, y2);
        }

        SelectObject(hdc, old_brush);
        SelectObject(hdc, old_pen);
        DeleteObject(pen);
    }

    /* Recognition label. */
    if (detection_count > 0 && recognition_enabled) {
        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, RGB(255, 255, 0));
        TextOutA(hdc, 20, 50, recognition_label, (int)strlen(recognition_label));
    }

    {
        RECT box = {10, 10, 280, 48};
        HBRUSH brush = CreateSolidBrush(RGB(0, 0, 0));
        FillRect(hdc, &box, brush);
        DeleteObject(brush);

        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, RGB(0, 255, 0));
        char text[128];
        snprintf(text, sizeof(text), "PICO | Faces: %d | E=Enroll R=Recognize Q=Quit", detection_count);
        TextOutA(hdc, 20, 18, text, (int)strlen(text));
    }
}

static LRESULT CALLBACK window_proc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg) {
        case WM_PAINT: {
            PAINTSTRUCT ps;
            RECT client;
            HDC hdc = BeginPaint(hwnd, &ps);
            GetClientRect(hwnd, &client);

            if (frame)
                draw_frame(hdc, &client);

            EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
    }

    return DefWindowProcA(hwnd, msg, wParam, lParam);
}

static HWND create_window(HINSTANCE instance)
{
    WNDCLASSA wc;
    HWND hwnd;

    ZeroMemory(&wc, sizeof(wc));
    wc.lpfnWndProc = window_proc;
    wc.hInstance = instance;
    wc.lpszClassName = "PureCFaceDetector";
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);

    if (!RegisterClassA(&wc))
        die("Could not register Windows window class.");

    hwnd = CreateWindowA(
        "PureCFaceDetector",
        "Pure C Face Detector",
        WS_OVERLAPPEDWINDOW,
        CW_USEDEFAULT, CW_USEDEFAULT,
        900, 700,
        NULL, NULL, instance, NULL
    );

    if (!hwnd)
        die("Could not create window.");

    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);

    return hwnd;
}

int main(int argc, char **argv)
{
    HINSTANCE instance = GetModuleHandleA(NULL);
    HWND hwnd;
    MSG msg;
    int running = 1;

    if (argc != 2) {
        printf("Usage:\n");
        printf("  face_detector.exe \"Camera Name\"\n\n");
        printf("Example:\n");
        printf("  face_detector.exe \"Integrated Camera\"\n\n");
        printf("Find camera names with:\n");
        printf("  ffmpeg -list_devices true -f dshow -i dummy\n");
        return 1;
    }

    cascade = load_file("models\\facefinder", &cascade_size);
    if (!cascade) {
        die("Could not load models\\facefinder. Run setup.bat first.");
    }

    frame = (unsigned char *)malloc(WIDTH * HEIGHT * 2);
    gray_frame = (unsigned char *)malloc(WIDTH * HEIGHT);
    rgb_frame = (unsigned char *)malloc(WIDTH * HEIGHT * 3);
    if (!frame || !gray_frame || !rgb_frame)
        die("Not enough memory.");

    memset(frame, 0, WIDTH * HEIGHT * 2);
    memset(gray_frame, 0, WIDTH * HEIGHT);
    memset(rgb_frame, 0, WIDTH * HEIGHT * 3);

    template_loaded = load_template();

    printf("Starting camera: %s\n", argv[1]);
    printf("Resolution: %dx%d\n", WIDTH, HEIGHT);
    printf("E = enroll current face, R = recognition ON/OFF, Q = quit.\n");
    if (template_loaded)
        printf("Saved face template loaded from %s.\n", TEMPLATE_FILE);
    else
        printf("No saved face template yet. Press E to enroll.\n");

    if (!start_ffmpeg(argv[1])) {
        die("Could not start FFmpeg. Is ffmpeg.exe installed and in PATH?");
    }

    hwnd = create_window(instance);

    while (running) {
        /*
           Process pending Windows messages so the GUI remains responsive.
        */
        
        while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) {
                running = 0;
                break;
            }

            if (msg.message == WM_KEYDOWN) {
                if (msg.wParam == 'Q') {
                    running = 0;
                    break;
                }
                if (msg.wParam == 'E') {
                    enroll_requested = 1;
                    enroll_frames = 0;
                    printf("Enrollment started. Keep your face inside the box.\n");
                }
                if (msg.wParam == 'R') {
                    recognition_enabled = !recognition_enabled;
                    printf("Recognition %s.\n", recognition_enabled ? "ON" : "OFF");
                }
            }

            TranslateMessage(&msg);
            DispatchMessageA(&msg);
        }
        

        if (!running)
            break;

        /* One YUYV422 frame = WIDTH * HEIGHT * 2 bytes. */
        if (!read_all(ffmpeg_stdout_read, frame, WIDTH * HEIGHT * 2)) {
            fprintf(stderr, "\nCamera stream ended.\n");
            break;
        }

        /* Convert YUYV422 to RGB for display and grayscale for PICO. */
        {
            int p, y0, u, y1, v;
            for (p = 0; p < WIDTH * HEIGHT * 2; p += 4) {
                int pixel = p / 2;
                int pair = pixel * 3;
                int Y0 = frame[p + 0];
                int U  = frame[p + 1] - 128;
                int Y1 = frame[p + 2];
                int V  = frame[p + 3] - 128;
                int r0 = Y0 + (int)(1.402f * V);
                int g0 = Y0 - (int)(0.344f * U + 0.714f * V);
                int b0 = Y0 + (int)(1.772f * U);
                int r1 = Y1 + (int)(1.402f * V);
                int g1 = Y1 - (int)(0.344f * U + 0.714f * V);
                int b1 = Y1 + (int)(1.772f * U);
                int idx0 = pixel;
                int idx1 = pixel + 1;
                if (r0 < 0) r0 = 0; if (r0 > 255) r0 = 255;
                if (g0 < 0) g0 = 0; if (g0 > 255) g0 = 255;
                if (b0 < 0) b0 = 0; if (b0 > 255) b0 = 255;
                if (r1 < 0) r1 = 0; if (r1 > 255) r1 = 255;
                if (g1 < 0) g1 = 0; if (g1 > 255) g1 = 255;
                if (b1 < 0) b1 = 0; if (b1 > 255) b1 = 255;
                rgb_frame[idx0 * 3 + 0] = (unsigned char)b0;
                rgb_frame[idx0 * 3 + 1] = (unsigned char)g0;
                rgb_frame[idx0 * 3 + 2] = (unsigned char)r0;
                rgb_frame[idx1 * 3 + 0] = (unsigned char)b1;
                rgb_frame[idx1 * 3 + 1] = (unsigned char)g1;
                rgb_frame[idx1 * 3 + 2] = (unsigned char)r1;
                gray_frame[idx0] = (unsigned char)((299*r0 + 587*g0 + 114*b0) / 1000);
                gray_frame[idx1] = (unsigned char)((299*r1 + 587*g1 + 114*b1) / 1000);
            }
        }

        detection_count = find_objects(
            detections, MAX_DETECTIONS, cascade, 0.0f,
            gray_frame, HEIGHT, WIDTH, WIDTH,
            1.15f, 0.12f, 80.0f, 400.0f
        );

        detection_count = cluster_detections(detections, detection_count);
        detection_count = stabilize_detections(detections, detection_count);

        /* Replace raw detections with only stable detections. */
        if (detection_count > 0) {
            memcpy(detections, stable_detections,
                   (size_t)detection_count * 4 * sizeof(float));
        }

        /* Use the first stable face for this simple recognition prototype. */
        if (detection_count > 0) {
            unsigned char current_face[FACE_SIZE * FACE_SIZE];

            if (extract_face_template(gray_frame, &detections[0], current_face)) {
                if (enroll_requested) {
                    /* Collect a few frames, then save the latest normalized face. */
                    memcpy(face_template, current_face, sizeof(face_template));
                    enroll_frames++;

                    if (enroll_frames >= 10) {
                        if (save_template()) {
                            template_loaded = 1;
                            recognition_enabled = 1;
                            printf("Face enrolled and saved to %s.\n", TEMPLATE_FILE);
                        } else {
                            printf("Could not save %s.\n", TEMPLATE_FILE);
                        }
                        enroll_requested = 0;
                        enroll_frames = 0;
                    }
                }

                if (recognition_enabled && template_loaded) {
                    float distance = compare_faces(face_template, current_face);
                    if (distance < RECOGNITION_THRESHOLD)
                        snprintf(recognition_label, sizeof(recognition_label), "KNOWN (%.1f)", distance);
                    else
                        snprintf(recognition_label, sizeof(recognition_label), "UNKNOWN (%.1f)", distance);
                }
            }
        }

        InvalidateRect(hwnd, NULL, FALSE);
        UpdateWindow(hwnd);
    }

    stop_ffmpeg();

    if (cascade)
        free(cascade);

    if (frame)
        free(frame);
    if (gray_frame)
        free(gray_frame);
    if (rgb_frame)
        free(rgb_frame);

    return 0;
}
