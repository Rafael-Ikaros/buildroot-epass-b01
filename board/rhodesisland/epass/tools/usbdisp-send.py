def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--image', help='静态图片')
    ap.add_argument('--mirror', action='store_true', help='X11 屏幕镜像')
    ap.add_argument('--jpeg', action='store_true', help='使用 MJPEG 压缩流（设备端 libjpeg 解码）')
    ap.add_argument('--h264', action='store_true', help='使用 H.264 压缩流（设备端 cedrus 硬解）')
    ap.add_argument('--h264-file', help='发送预编码 Annex-B H.264 文件，绕过主机抓屏')
    ap.add_argument('--wayland', action='store_true', help='使用 wf-recorder 在 Wayland 下抓屏')
    ap.add_argument('--fps', type=int, default=10)
    ap.add_argument('--size', default='800x1280')
    ap.add_argument('--capture-size', default='800x1280',
                     help='抓取区域，默认左侧2560x1600屏中心800x1280')
    ap.add_argument('--capture-offset', default='auto',
                     help='抓取起点，默认自动取左侧活动屏中心')

    args = ap.parse_args()

    w, h = map(int, args.size.split('x'))

    dev = find_device()
    if not dev:
        print('未找到 1d6b:0207 设备。lsusb 检查是否已切到 USB副屏 模式。')
        sys.exit(1)
    busnum, devnum, ep = dev
    print(f'设备: bus {busnum} dev {devnum} ep 0x{ep:02x}')

    fd = usbfs_open(busnum, devnum, ep)

    send_frame(fd, ep, CMD_INIT, 0, w, h, b'')
    print(f'INIT {w}x{h} 已发送')
    time.sleep(0.5)

    seq = 0
    if args.image:
        frame = load_image_rgb565(args.image, w, h)
        while True:
            send_frame(fd, ep, CMD_RAW, seq, w, h, frame)
            seq += 1
            print(f'\r帧 {seq}', end='', flush=True)
            time.sleep(1.0)
    elif args.h264_file:
        with open(args.h264_file, 'rb') as stream:
            send_h264_bytes(fd, ep, stream, w, h)
    elif args.mirror:
        display = os.environ.get('DISPLAY', ':0.0')
        frame_bytes = w * h * 2
        try:
            cw, ch = (int(v) for v in args.capture_size.split('x', 1))
        except ValueError:
            ap.error('--capture-size 必须是宽x高')
        if args.capture_offset == 'auto':
            try:
                info = subprocess.run(['xrandr', '--listmonitors'],
                                       check=True, capture_output=True,
                                       text=True).stdout
                geom = re.search(r'^\s*\d+:\s+\+?\S+\s+(\d+)/[^x]+x(\d+)/[^+]+\+(\d+)\+(\d+)',
                                  info, re.MULTILINE)
                if not geom:
                    raise ValueError('no monitor geometry')
                mw, mh, mx, my = (int(v) for v in geom.groups())
                ox = mx + max(0, (mw - cw) // 2)
                oy = my + max(0, (mh - ch) // 2)
            except (OSError, subprocess.CalledProcessError, ValueError):
                ap.error('无法自动读取 monitor 几何，请使用 --capture-offset x,y')
        else:
            try:
                ox, oy = (int(v) for v in args.capture_offset.split(',', 1))
            except ValueError:
                ap.error('--capture-offset 必须是 x,y 或 auto')
        
        input_args = []
        if args.wayland and os.environ.get('XDG_SESSION_TYPE') == 'wayland':
            # 为了兼容性，去掉 -g 参数。wf-recorder 将抓取全屏，ffmpeg 负责缩放。
            input_args = ['-f', 'rawvideo', '-i', 'wf-recorder']
        elif args.h264:
            send_h264_stream(fd, ep, None, w, h, args.fps,
                             args.capture_size, args.capture_offset)
            return
        if args.jpeg:
            output_args = ['-c:v', 'mjpeg', '-q:v', '7', '-f', 'image2pipe', '-']
        else:
            output_args = ['-pix_fmt', 'rgb565le', '-f', 'rawvideo', '-']
        
        if not input_args:
            input_args = ['-video_size', f'{cw}x{ch}', '-i', f'{display}+{ox},{oy}']

        proc = subprocess.Popen(
            ['ffmpeg', '-loglevel', 'error',
             '-framerate', str(args.fps),
             *input_args,
             '-vf', f'scale={w}:{h}',
             *output_args],
            stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        
        source = args.capture_size or '全屏'
        print(f'mirror: 抓取 {source}+{ox},{oy} -> {w}x{h}@{args.fps} ffmpeg pid={proc.pid}')
        jpeg_pending = b''
        try:
            while True:
                if args.jpeg:
                    jpeg_pending += proc.stdout.read(4096)
                    if not jpeg_pending:
                        err = proc.stderr.read().decode(errors='replace')
                        print(f'\nffmpeg 退出: {err[:500]}')
                        return
                    soi = jpeg_pending.find(b'\xff\xd8')
                    if soi < 0:
                        jpeg_pending = jpeg_pending[-1:]
                        continue
                    if soi:
                        jpeg_pending = jpeg_pending[soi:]
                    eoi = jpeg_pending.find(b'\xff\xd9', 2)
                    if eoi < 0:
                        continue
                    end = eoi + 2
                    frame = jpeg_pending[:end]
                    jpeg_pending = jpeg_pending[end:]
                    send_frame(fd, ep, CMD_JPEG, seq, w, h, frame)
                else:
                    buf = b''
                    while len(buf) < frame_bytes:
                        chunk = proc.stdout.read(frame_bytes - len(buf))
                        if not chunk:
                            err = proc.stderr.read().decode(errors='replace')
                            print(f'\nffmpeg 退出: {err[:500]}')
                            return
                        buf += chunk
                    send_frame(fd, ep, CMD_RAW, seq, w, h, buf)
                seq += 1
                if seq % 30 == 1:
                    print(f'\r帧 {seq}', end='', flush=True)
        except Exception as e:
            print(f'\nMirror error: {e}')
        finally:
            if 'proc' in locals() and proc.poll() is None:
                proc.terminate()
    else:
        send_frame(fd, ep, CMD_PING, 0, w, h, b'')
        print('PING 已发送,看设备端 dmesg')
