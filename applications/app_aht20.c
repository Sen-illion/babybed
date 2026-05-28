#include <rtthread.h>
#include <rtdevice.h>
#include <string.h>

#include "app_aht20.h"

#define AHT20_CMD_NORMAL        0xA8
#define AHT20_CMD_CALIBRATE     0xE1
#define AHT20_CMD_TRIGGER       0xAC
#define AHT20_INIT_DELAY_MS     500
#define AHT20_CALIB_DELAY_MS    450
#define AHT20_MEASURE_DELAY_MS  80

typedef struct
{
    struct rt_i2c_bus_device *bus;
    rt_uint8_t addr;
    rt_mutex_t lock;
    rt_bool_t initialized;
} app_aht20_ctx_t;

static app_aht20_ctx_t g_aht20 = {0};

static rt_uint32_t aht20_now_ms(void)
{
    return (rt_uint32_t)((rt_tick_get() * 1000UL) / RT_TICK_PER_SECOND);
}

static rt_err_t aht20_write_cmd(rt_uint8_t cmd, rt_uint8_t data0, rt_uint8_t data1)
{
    rt_uint8_t buf[3];
    struct rt_i2c_msg msg;

    buf[0] = cmd;
    buf[1] = data0;
    buf[2] = data1;

    msg.addr  = g_aht20.addr;
    msg.flags = RT_I2C_WR;
    msg.buf   = buf;
    msg.len   = 3;

    if (rt_i2c_transfer(g_aht20.bus, &msg, 1) == 1)
        return RT_EOK;
    else
        return -RT_ERROR;
}

static rt_err_t aht20_read_regs(rt_uint8_t len, rt_uint8_t *buf)
{
    struct rt_i2c_msg msg;

    msg.addr  = g_aht20.addr;
    msg.flags = RT_I2C_RD;
    msg.buf   = buf;
    msg.len   = len;

    if (rt_i2c_transfer(g_aht20.bus, &msg, 1) == 1)
        return RT_EOK;
    else
        return -RT_ERROR;
}

static rt_err_t aht20_check_calibrated(void)
{
    rt_uint8_t status;

    if (aht20_read_regs(1, &status) != RT_EOK)
        return -RT_ERROR;

    if ((status & 0x68) == 0x08)
        return RT_EOK;
    else
        return -RT_ERROR;
}

static rt_err_t aht20_sensor_init(void)
{
    rt_err_t ret;

    ret = aht20_write_cmd(AHT20_CMD_NORMAL, 0x00, 0x00);
    if (ret != RT_EOK)
        return ret;
    rt_thread_mdelay(AHT20_INIT_DELAY_MS);

    ret = aht20_write_cmd(AHT20_CMD_CALIBRATE, 0x08, 0x00);
    if (ret != RT_EOK)
        return ret;
    rt_thread_mdelay(AHT20_CALIB_DELAY_MS);

    return RT_EOK;
}

rt_err_t app_aht20_init(const char *i2c_bus_name)
{
    if (g_aht20.initialized)
        return RT_EOK;

    g_aht20.bus = (struct rt_i2c_bus_device *)rt_device_find(i2c_bus_name);
    if (g_aht20.bus == RT_NULL)
    {
        rt_kprintf("[aht20] i2c bus %s not found\r\n", i2c_bus_name);
        return -RT_ERROR;
    }

    g_aht20.addr = APP_AHT20_DEFAULT_ADDR;

    g_aht20.lock = rt_mutex_create("mx_aht20", RT_IPC_FLAG_PRIO);
    if (g_aht20.lock == RT_NULL)
    {
        rt_kprintf("[aht20] mutex create failed\r\n");
        return -RT_ENOMEM;
    }

    if (aht20_sensor_init() != RT_EOK)
    {
        rt_kprintf("[aht20] sensor init failed\r\n");
        rt_mutex_delete(g_aht20.lock);
        g_aht20.lock = RT_NULL;
        return -RT_ERROR;
    }

    g_aht20.initialized = RT_TRUE;
    rt_kprintf("[aht20] init ok on %s addr=0x%02X\r\n", i2c_bus_name, g_aht20.addr);

    return RT_EOK;
}

rt_err_t app_aht20_read(app_aht20_data_t *out_data)
{
    rt_uint8_t raw[6];
    rt_uint32_t raw_temp;
    rt_uint32_t raw_humi;

    if (out_data == RT_NULL)
        return -RT_EINVAL;

    if (!g_aht20.initialized || g_aht20.lock == RT_NULL)
        return -RT_ERROR;

    rt_mutex_take(g_aht20.lock, RT_WAITING_FOREVER);

    aht20_write_cmd(AHT20_CMD_TRIGGER, 0x33, 0x00);
    rt_thread_mdelay(AHT20_MEASURE_DELAY_MS);

    if (aht20_check_calibrated() != RT_EOK)
    {
        rt_kprintf("[aht20] sensor uncalibrated, re-init\r\n");
        aht20_sensor_init();
        rt_mutex_release(g_aht20.lock);
        out_data->valid = RT_FALSE;
        return -RT_ERROR;
    }

    if (aht20_read_regs(6, raw) != RT_EOK)
    {
        rt_mutex_release(g_aht20.lock);
        out_data->valid = RT_FALSE;
        return -RT_ERROR;
    }

    rt_mutex_release(g_aht20.lock);

    raw_humi = ((rt_uint32_t)raw[1] << 12)
             | ((rt_uint32_t)raw[2] << 4)
             | ((rt_uint32_t)raw[3] >> 4);

    raw_temp = (((rt_uint32_t)raw[3] & 0x0F) << 16)
             | ((rt_uint32_t)raw[4] << 8)
             | ((rt_uint32_t)raw[5]);

    out_data->humidity    = (float)raw_humi * 100.0f / (float)(1 << 20);
    out_data->temperature = (float)raw_temp * 200.0f / (float)(1 << 20) - 50.0f;
    out_data->valid       = RT_TRUE;
    out_data->ts_ms       = aht20_now_ms();

    return RT_EOK;
}
