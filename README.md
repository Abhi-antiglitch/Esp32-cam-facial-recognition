# Pure C Face Detector — Windows

This project is a real webcam face detector.

## Language

The application and detector runtime are compiled as C:

- `main.c`
- `picornt.c`

The detector is the PICO runtime by Nenad Markus et al. It is a real-time object detector whose reference runtime has no specific library dependencies and can be compiled with a standard C compiler.

## Camera

FFmpeg is used only as the camera-input backend. On Windows it uses DirectShow (`dshow`) to access the webcam and converts the camera stream to raw grayscale frames.

The C program starts FFmpeg as a child process and reads those raw frames through a pipe.

## Display

The preview window is native Win32/GDI. No Python, OpenCV, C++, or simulation is used by the application.

## Requirements

1. Windows 10/11
2. MinGW-w64 GCC
3. FFmpeg with DirectShow support
4. A webcam

### Install GCC

One convenient option is MSYS2:

https://www.msys2.org/

After installing MSYS2, install the MinGW GCC toolchain and ensure `gcc` is available from the terminal used to build this project.

### Install FFmpeg

Install an FFmpeg Windows build and add its `bin` directory to PATH.

Then verify:

```text
gcc --version
ffmpeg -version
```

The FFmpeg build needs DirectShow support. FFmpeg documents the Windows `dshow` input device here:

https://ffmpeg.org/ffmpeg-devices.html

## Setup

Open Command Prompt in this directory:

```text
setup.bat
```

This downloads:

```text
picornt.c
picornt.h
models\facefinder
```

from the upstream PICO repository.

## Build

```text
build.bat
```

This runs:

```text
gcc -std=c11 -O2 -Wall -Wextra -o face_detector.exe main.c picornt.c -lgdi32 -luser32
```

The important part is that the project source is compiled by GCC as C.

## Find your camera

Run:

```text
ffmpeg -list_devices true -f dshow -i dummy
```

You should see something similar to:

```text
DirectShow video devices
    "Integrated Camera"
```

## Run

For example:

```text
face_detector.exe "Integrated Camera"
```

A window should appear showing the live camera image.

When a face is detected, a green rectangle is drawn around it.

Press `Q` or close the window to stop.

## What the detector does

```text
Camera
  |
  v
FFmpeg / DirectShow
  |
  v
640 x 480 grayscale frame
  |
  v
PICO detector
  |
  v
candidate face locations
  |
  v
cluster detections
  |
  v
green bounding boxes
```

PICO returns each detection as:

```text
center row
center column
size
quality
```

The program converts that information into a rectangle for display.

## Important

This is FACE DETECTION, not FACE RECOGNITION.

It answers:

> "Is there a face, and where is it?"

It does NOT answer:

> "Who is this person?"

We can add recognition later after detection is working reliably.

## Privacy

The program processes frames locally. It does not upload frames to a server or call a cloud AI service. FFmpeg only receives the local camera stream and sends raw frames to the local C program.

## License

The PICO runtime is released under the MIT License. See the upstream repository for its license and attribution:

https://github.com/nenadmarkus/pico
# Esp32-cam-facial-recognition
An embedded face recognition system developed using the ESP32-CAM module and C programming.  The system captures facial information, registers new faces through a button interface and identifies whether detected face belongs to a previously registered individual. Uses a recognition score and a pre-defined threshold to determine whether known or not
