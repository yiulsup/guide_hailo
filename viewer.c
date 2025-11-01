#include <gst/gst.h>
#include <libusb-1.0/libusb.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define WIDTH 256
#define HEIGHT 192
#define SPLIT_LINE 140
#define RGB_WIDTH 640
#define RGB_HEIGHT 640
#define FRAME_SIZE (WIDTH * HEIGHT * 2)

int main(int argc, char *argv[]) {
    libusb_device_handle *dev_handle;
    GstElement *pipeline, *appsrc;
    GstBuffer *buffer;
    GstMapInfo map;
    GstFlowReturn ret;

    libusb_context *ctx = NULL;
    libusb_init(&ctx);

    // USB open
    dev_handle = libusb_open_device_with_vid_pid(ctx, 0x04b4, 0xf7f7);
    if (!dev_handle) {
        fprintf(stderr, "❌ Cannot open USB device\n");
        return EXIT_FAILURE;
    }

    libusb_claim_interface(dev_handle, 0);

    // GStreamer init
    gst_init(&argc, &argv);
    pipeline = gst_parse_launch(
        "appsrc name=mysrc is-live=true block=true format=time do-timestamp=true "
        "caps=video/x-raw,format=RGB,width=640,height=640,framerate=30/1 ! "
        "hailonet hef-path=best.hef ! "
        "hailofilter function-name=yolov5 so-path=/usr/lib/aarch64-linux-gnu/hailo/tappas/post_processes/libyolo_post.so config-path=/home/soo/work/exercise_2/best.json qos=false ! "
        "hailooverlay ! videoconvert ! autovideosink",
        NULL);

    appsrc = gst_bin_get_by_name(GST_BIN(pipeline), "mysrc");
    gst_element_set_state(pipeline, GST_STATE_PLAYING);

    uint8_t *usb_data = malloc(FRAME_SIZE);
    uint16_t prev_bottom[WIDTH * (HEIGHT - SPLIT_LINE)] = {0};

    printf("\U0001F4E1 Streaming to Hailo... Press Ctrl+C to quit\n");

    while (1) {
        int actual_length = 0;
        int r = libusb_bulk_transfer(dev_handle, 0x81, usb_data, FRAME_SIZE, &actual_length, 1000);
        if (r != 0 || actual_length != FRAME_SIZE) {
            fprintf(stderr, "USB Read error or incomplete frame: %d bytes\n", actual_length);
            continue;
        }

        // Frame processing: reassemble with previous bottom
        uint16_t current_frame[HEIGHT][WIDTH];
        memcpy(current_frame, usb_data, FRAME_SIZE);

        uint16_t corrected[HEIGHT][WIDTH];
        memcpy(corrected, prev_bottom, sizeof(uint16_t) * WIDTH * (HEIGHT - SPLIT_LINE));
        memcpy(&corrected[HEIGHT - SPLIT_LINE], current_frame, sizeof(uint16_t) * WIDTH * SPLIT_LINE);
        memcpy(prev_bottom, &current_frame[SPLIT_LINE], sizeof(uint16_t) * WIDTH * (HEIGHT - SPLIT_LINE));

        // Normalize and convert to RGB
        uint8_t rgb[RGB_HEIGHT][RGB_WIDTH][3] = {{{0}}};
        for (int y = 0; y < HEIGHT; y++) {
            for (int x = 0; x < WIDTH; x++) {
                uint8_t val = corrected[y][x] >> 4; // Simple normalization (for demo)
                for (int dy = 0; dy < RGB_HEIGHT / HEIGHT; dy++) {
                    for (int dx = 0; dx < RGB_WIDTH / WIDTH; dx++) {
                        int ry = y * (RGB_HEIGHT / HEIGHT) + dy;
                        int rx = x * (RGB_WIDTH / WIDTH) + dx;
                        rgb[ry][rx][0] = val;
                        rgb[ry][rx][1] = val;
                        rgb[ry][rx][2] = val;
                    }
                }
            }
        }

        // Push buffer
        buffer = gst_buffer_new_allocate(NULL, sizeof(rgb), NULL);
        buffer = gst_buffer_make_writable(buffer);
        if (gst_buffer_map(buffer, &map, GST_MAP_WRITE)) {
            memcpy(map.data, rgb, sizeof(rgb));
            gst_buffer_unmap(buffer, &map);
        }

        GST_BUFFER_PTS(buffer) = gst_util_uint64_scale(g_get_monotonic_time(), GST_USECOND, 1);
        GST_BUFFER_DURATION(buffer) = gst_util_uint64_scale(1, GST_SECOND, 30);

        g_signal_emit_by_name(appsrc, "push-buffer", buffer, &ret);
        gst_buffer_unref(buffer);
    }

    gst_element_set_state(pipeline, GST_STATE_NULL);
    gst_object_unref(appsrc);
    gst_object_unref(pipeline);
    libusb_close(dev_handle);
    libusb_exit(ctx);
    free(usb_data);

    return 0;
}
