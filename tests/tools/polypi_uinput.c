// polypi_uinput: a virtual USB keyboard for automated checks on the Pi.
// Creates a uinput keyboard and reads commands from stdin, one per line:
//   d CODE    key down (Linux key code, linux/input-event-codes.h)
//   u CODE    key up
//   p         print "ok" (lets the sender wait until everything before it was injected)
// The key names live on the sending side (scripts/pi_keys.py), so this stays tiny. polypi sees the
// device like any keyboard (SDL evdev on KMSDRM). Needs write access to /dev/uinput (root).
#include <fcntl.h>
#include <linux/uinput.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void emit(int fd, int type, int code, int value)
{
    struct input_event ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = (unsigned short)type;
    ev.code = (unsigned short)code;
    ev.value = value;
    if (write(fd, &ev, sizeof(ev)) != (ssize_t)sizeof(ev))
        perror("polypi_uinput: write");
}

int main(void)
{
    int fd = open("/dev/uinput", O_WRONLY | O_NONBLOCK);
    if (fd < 0)
    {
        perror("polypi_uinput: /dev/uinput");
        return 1;
    }
    ioctl(fd, UI_SET_EVBIT, EV_KEY);
    ioctl(fd, UI_SET_EVBIT, EV_SYN);
    for (int k = 1; k < 256; ++k)
        ioctl(fd, UI_SET_KEYBIT, k);

    struct uinput_setup setup;
    memset(&setup, 0, sizeof(setup));
    setup.id.bustype = BUS_USB;
    setup.id.vendor = 0x1209; // pid.codes test VID
    setup.id.product = 0x0001;
    strcpy(setup.name, "PolyPI virtual keyboard");
    if (ioctl(fd, UI_DEV_SETUP, &setup) < 0 || ioctl(fd, UI_DEV_CREATE) < 0)
    {
        perror("polypi_uinput: create");
        return 1;
    }
    printf("ready\n");
    fflush(stdout);

    char line[64];
    while (fgets(line, sizeof(line), stdin) != NULL)
    {
        int code = 0;
        if ((line[0] == 'd' || line[0] == 'u') && sscanf(line + 1, "%d", &code) == 1 && code > 0 && code < 256)
        {
            emit(fd, EV_KEY, code, line[0] == 'd' ? 1 : 0);
            emit(fd, EV_SYN, SYN_REPORT, 0);
        }
        else if (line[0] == 'p')
        {
            printf("ok\n");
            fflush(stdout);
        }
    }
    ioctl(fd, UI_DEV_DESTROY);
    close(fd);
    return 0;
}
