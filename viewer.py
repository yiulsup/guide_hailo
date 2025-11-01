import usb.core
import usb.util
import numpy as np
import cv2
import time
import ctypes
import gi
gi.require_version('Gst', '1.0')
from gi.repository import Gst, GObject

# GStreamer 초기화
Gst.init(None)

# GStreamer pipeline 생성
pipeline_str = '''
appsrc name=mysrc is-live=true block=true format=time do-timestamp=true 
caps=video/x-raw,format=RGB,width=640,height=640,framerate=0/1 !
queue max-size-buffers=5 leaky=downstream !
hailonet hef-path=best.hef force-writable=true !
queue ! 
hailofilter function-name=yolov5 so-path=/usr/lib/aarch64-linux-gnu/hailo/tappas/post_processes/libyolo_post.so config-path=/home/soo/work/exercise_2/best.json qos=false !
queue ! 
hailooverlay !
videoconvert !
queue !
videorate drop-only=true !
ximagesink sync=false max-lateness=0 qos=true
'''

pipeline = Gst.parse_launch(pipeline_str)
appsrc = pipeline.get_by_name("mysrc")
pipeline.set_state(Gst.State.PLAYING)

# USB 장치 설정
dev = usb.core.find(idVendor=0x04b4, idProduct=0xf7f7)
if dev is None:
    raise ValueError("Mini212G2 device failed to open.")
if dev.is_kernel_driver_active(0):
    dev.detach_kernel_driver(0)
dev.set_configuration()

cfg = dev.get_active_configuration()
intf = cfg[(0, 0)]
ep = usb.util.find_descriptor(
    intf,
    custom_match=lambda e: usb.util.endpoint_direction(e.bEndpointAddress) == usb.util.ENDPOINT_IN
)

# 설정
width, height = 256, 192
frame_size = width * height * 2
split_line = 47 
prev_bottom = None
cnt = 0

print("📡 Streaming to Hailo... Press 'q' to quit, 'c' to capture")

while True:
    try:
        data = dev.read(ep.bEndpointAddress, frame_size, timeout=1000)
        if len(data) != frame_size:
            continue
        
        frame = np.frombuffer(data, dtype=np.uint16).reshape((height, width))
        if prev_bottom is None:
            prev_bottom = frame[split_line:]
            continue

        current_top = frame[:split_line]
        corrected_frame = np.vstack((prev_bottom, current_top))
        prev_bottom = frame[split_line:]

        # 정규화 + 8-bit 변환
        normalized_8bit = cv2.normalize(corrected_frame, None, 0, 255, cv2.NORM_MINMAX).astype(np.uint8)
        rgb_frame = cv2.cvtColor(normalized_8bit, cv2.COLOR_GRAY2RGB)
        resized_rgb = cv2.resize(rgb_frame, (640, 640), interpolation=cv2.INTER_NEAREST )

        # GStreamer용 버퍼 푸시 (force writable with new memory)
        data_bytes = resized_rgb.tobytes()
        buf = Gst.Buffer.new_allocate(None, len(data_bytes), None)

        buf.duration = Gst.util_uint64_scale_int(1, Gst.SECOND, 30)
        timestamp = Gst.util_get_timestamp()
        buf.pts = timestamp
        buf.dts = timestamp

# Push to appsrc
        ret = appsrc.emit("push-buffer", buf)
        if ret != Gst.FlowReturn.OK:
            print(f"❌ GStreamer push-buffer failed: {ret}")
            break  # or continue, if you want to keep running
        else:
            print("✅ Buffer pushed successfully")


    except usb.core.USBError as e:
        print("USB Error:", e)
        continue

# 종료 처리
pipeline.set_state(Gst.State.NULL)
usb.util.dispose_resources(dev)
cv2.destroyAllWindows()
