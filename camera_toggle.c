/*
 * camera_toggle.c - Toggle Lenovo IdeaPad camera via direct EC port I/O
 * 
 * This program communicates directly with the Embedded Controller (EC)
 * to toggle the camera power state on Lenovo IdeaPad Gaming 3i (82K1).
 *
 * EC register layout (from SSDT4 DSDT):
 *   EC[0x00] = VCMD (command register)
 *   EC[0x01] = VDAT (data register)
 *   EC[0x02] = VSTA (status register)
 *
 * VPC command protocol:
 *   write_ec_data(cmd, data):
 *     1. EC[0x01] = data   (write data value)
 *     2. EC[0x00] = cmd    (send command)
 *     3. Poll EC[0x00] until == 0 (command completed)
 *
 *   read_ec_data(cmd):
 *     1. EC[0x00] = cmd    (send read command)
 *     2. Poll EC[0x00] until == 0 (command completed)
 *     3. Return EC[0x01]   (read data value)
 *
 * Camera commands:
 *   VPCCMD_R_CAMERA = 0x1D (read camera state)
 *   VPCCMD_W_CAMERA = 0x1E (write camera state, 0=off, 1=on)
 *
 * Must be run as root.
 *
 * Usage: sudo ./camera_toggle [on|off|status|toggle]
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/io.h>

/* EC port addresses (standard ACPI EC) */
#define EC_DATA 0x62
#define EC_SC   0x66  /* Status/Command port */

/* EC status bits */
#define EC_SC_IBF 0x02  /* Input Buffer Full */
#define EC_SC_OBF 0x01  /* Output Buffer Full */

/* EC commands for reading/writing EC RAM */
#define EC_SC_READ  0x80
#define EC_SC_WRITE 0x81

/* VPC register offsets in EC RAM (from SSDT4 OperationRegion ECF2) */
#define EC_VCMD  0x00  /* Command register */
#define EC_VDAT  0x01  /* Data register */
#define EC_VSTA  0x02  /* Status register (unused for now) */

/* VPC commands (from ideapad-laptop.c enum) */
#define VPCCMD_R_CAMERA 0x1D
#define VPCCMD_W_CAMERA 0x1E

static int ec_wait_input_empty(void)
{
    int i;
    for (i = 0; i < 10000; i++) {
        if (!(inb(EC_SC) & EC_SC_IBF))
            return 0;
        usleep(10);
    }
    return -1;
}

static int ec_wait_output_full(void)
{
    int i;
    for (i = 0; i < 10000; i++) {
        if (inb(EC_SC) & EC_SC_OBF)
            return 0;
        usleep(10);
    }
    return -1;
}

static unsigned char ec_read(unsigned char addr)
{
    ec_wait_input_empty();
    outb(EC_SC_READ, EC_SC);
    ec_wait_input_empty();
    outb(addr, EC_DATA);
    ec_wait_output_full();
    return inb(EC_DATA);
}

static void ec_write(unsigned char addr, unsigned char val)
{
    ec_wait_input_empty();
    outb(EC_SC_WRITE, EC_SC);
    ec_wait_input_empty();
    outb(addr, EC_DATA);
    ec_wait_input_empty();
    outb(val, EC_DATA);
}

/* 
 * Read data from EC via VPC protocol:
 * 1. Write command to VCMD register
 * 2. Wait for VCMD to become 0 (command completed)
 * 3. Read result from VDAT register
 */
static int vpc_read_ec_data(unsigned char cmd, unsigned char *data)
{
    int i;
    unsigned char vcmd_val;

    /* Send read command */
    ec_write(EC_VCMD, cmd);

    /* Wait for command completion (VCMD becomes 0) */
    for (i = 0; i < 200; i++) {
        usleep(5000); /* 5ms */
        vcmd_val = ec_read(EC_VCMD);
        if (vcmd_val == 0) {
            /* Read result data */
            *data = ec_read(EC_VDAT);
            return 0;
        }
    }

    fprintf(stderr, "Timeout waiting for VPC read (cmd=0x%02X, VCMD=0x%02X)\n", cmd, vcmd_val);
    return -1;
}

/* 
 * Write data to EC via VPC protocol:
 * 1. Write data value to VDAT register
 * 2. Write command to VCMD register
 * 3. Wait for VCMD to become 0 (command completed)
 */
static int vpc_write_ec_data(unsigned char cmd, unsigned char val)
{
    int i;
    unsigned char vcmd_val;

    /* Write data first */
    ec_write(EC_VDAT, val);

    /* Send write command */
    ec_write(EC_VCMD, cmd);

    /* Wait for command completion (VCMD becomes 0) */
    for (i = 0; i < 200; i++) {
        usleep(5000); /* 5ms */
        vcmd_val = ec_read(EC_VCMD);
        if (vcmd_val == 0)
            return 0;
    }

    fprintf(stderr, "Timeout waiting for VPC write (cmd=0x%02X, VCMD=0x%02X)\n", cmd, vcmd_val);
    return -1;
}

int main(int argc, char *argv[])
{
    unsigned char camera_state;
    int ret;

    if (argc < 2) {
        fprintf(stderr, "Usage: %s [on|off|status|toggle]\n", argv[0]);
        fprintf(stderr, "\nControls the webcam power on Lenovo IdeaPad Gaming 3i.\n");
        fprintf(stderr, "Must be run as root (sudo).\n");
        return 1;
    }

    /* Get I/O port access */
    if (ioperm(EC_DATA, 1, 1) || ioperm(EC_SC, 1, 1)) {
        perror("ioperm failed (are you root?)");
        return 1;
    }

    /* Read current camera state */
    ret = vpc_read_ec_data(VPCCMD_R_CAMERA, &camera_state);
    if (ret) {
        fprintf(stderr, "Failed to read camera state\n");
        return 1;
    }

    printf("Current camera state: %s (%d)\n", camera_state ? "ON" : "OFF", camera_state);

    if (strcmp(argv[1], "status") == 0) {
        return 0;
    }

    int new_state;
    if (strcmp(argv[1], "on") == 0) {
        new_state = 1;
    } else if (strcmp(argv[1], "off") == 0) {
        new_state = 0;
    } else if (strcmp(argv[1], "toggle") == 0) {
        new_state = camera_state ? 0 : 1;
    } else {
        fprintf(stderr, "Unknown command: %s\n", argv[1]);
        return 1;
    }

    if (camera_state == new_state) {
        printf("Camera is already %s\n", new_state ? "ON" : "OFF");
        return 0;
    }

    printf("Setting camera to %s...\n", new_state ? "ON" : "OFF");
    ret = vpc_write_ec_data(VPCCMD_W_CAMERA, new_state);
    if (ret) {
        fprintf(stderr, "Failed to set camera state\n");
        return 1;
    }

    /* Verify */
    usleep(500000); /* Wait 500ms for change to take effect */
    ret = vpc_read_ec_data(VPCCMD_R_CAMERA, &camera_state);
    if (ret) {
        fprintf(stderr, "Failed to verify camera state\n");
        return 1;
    }

    printf("Camera state after change: %s (%d)\n", camera_state ? "ON" : "OFF", camera_state);

    if (camera_state != new_state) {
        fprintf(stderr, "Warning: Camera state did not change as expected.\n");
        return 1;
    }

    printf("Success! Camera is now %s.\n", new_state ? "ON" : "OFF");
    printf("You may need to wait a few seconds for the USB device to re-enumerate.\n");
    return 0;
}
