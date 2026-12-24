/* Optional read-only media inspection for boards with no console attached. */
#include "gd32h77x_config.h"
#if !ENABLE_GD32H77X_SPI_NOR
#error "spi_nor_probe requires SPI NOR in the platform configuration"
#endif
#include "gd32h77x_spi_nor.h"
#include "tal_api.h"
#include "tkl_output.h"
#include "board_com_api.h"

static volatile struct {
    uint32_t jedec_id;
    uint32_t capacity;
    uint32_t checked;
    uint32_t last_used_end;
    uint32_t header[4];
    int32_t result;
} nor_probe = {.result = -1};

static void scan_nor(void)
{
    gd32h77x_spi_nor_info_t info;
    static uint32_t buf[1024];
    nor_probe.result = -1;
    if (gd32h77x_spi_nor_get_info(&info) != OPRT_OK || !info.size || info.size % sizeof(buf)) return;
    nor_probe.jedec_id = info.jedec_id;
    nor_probe.capacity = info.size;
    for (uint32_t pos = 0; pos < info.size; pos += sizeof(buf)) {
        if (gd32h77x_spi_nor_read(pos, buf, sizeof(buf)) != OPRT_OK) {
            PR_ERR("NOR read failed at 0x%08lx", (unsigned long)pos);
            return;
        }
        if (pos == 0) {
            for (unsigned i = 0; i < 4; ++i) nor_probe.header[i] = buf[i];
        }
        for (unsigned i = 0; i < sizeof(buf) / sizeof(buf[0]); ++i) {
            if (buf[i] != UINT32_MAX) {
                nor_probe.last_used_end = pos + sizeof(buf);
                break;
            }
        }
        nor_probe.checked = pos + sizeof(buf);
        if (nor_probe.checked % (256 * 1024) == 0) tal_system_sleep(1);
    }
    nor_probe.result = 0;
    PR_NOTICE("NOR checked %lu bytes, last nonempty 4 KiB block ends at 0x%08lx",
              (unsigned long)nor_probe.checked, (unsigned long)nor_probe.last_used_end);
}

static THREAD_HANDLE worker;

static void run(void *arg)
{
    (void)arg;
    tal_log_init(TAL_LOG_LEVEL_DEBUG, 1024, (TAL_LOG_OUTPUT_CB)tkl_log_output);
    if (board_register_hardware() == OPRT_OK) {
        scan_nor();
    } else {
        PR_ERR("Board initialization failed");
    }
    if (nor_probe.result != 0) {
        PR_ERR("NOR scan failed after %lu bytes", (unsigned long)nor_probe.checked);
    }
    tal_thread_delete(worker);
}

void tuya_app_main(void)
{
    OPERATE_RET rt;
    THREAD_CFG_T cfg = {.stackDepth = 12288, .priority = THREAD_PRIO_1, .thrdname = "nor_probe"};
    TUYA_CALL_ERR_LOG(tal_thread_create_and_start(&worker, NULL, NULL, run, NULL, &cfg));
}
