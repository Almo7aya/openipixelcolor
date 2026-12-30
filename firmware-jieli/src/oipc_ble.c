/* Bluetooth LE for openipixelcolor on JieLi chips: the GATT server and advertising. It takes the place of the
 * SDK example's server (apps/spp_and_le/examples/trans_data/ble_trans.c) and provides the same entry points to
 * the example's app shell (bt_ble_before_start_init, bt_ble_init, bt_ble_exit, ble_module_enable,
 * trans_disconnect); the build swaps the files (firmware-jieli/build.py).
 *
 *   0x00FA  the panel's command service, as on the stock firmware: write packets to FA02, replies are
 *           notified on FA03 (port_link.c)
 *   0xAE00  JieLi's update service (RCSP): AE01 / AE02, handled by the SDK (le_gatt_server.c)
 *
 * The advertisement carries the name ("LED_BLE_" and the last four bytes of the address) and the service
 * 0x00FA, so the web app finds the panel as it finds stock ones.
 *
 * Not on the 192 x 32: its Bluetooth is a separate chip (port_btchip.c) and the SDK's stack isn't started, so
 * none of this runs there. */
#include <string.h>
#include "system/app_core.h"
#include "system/includes.h"
#include "app_config.h"
#include "app_action.h"
#include "btstack/btstack_task.h"
#include "btstack/bluetooth.h"
#include "user_cfg.h"
#include "vm.h"
#include "btcontroller_modules.h"
#include "bt_common.h"
#include "3th_profile_api.h"
#include "le_common.h"
#include "rcsp_bluetooth.h"
#include "JL_rcsp_api.h"
#include "custom_cfg.h"
#include "btstack/btstack_event.h"
#include "gatt_common/le_gatt_common.h"
#include "oipc.h"

#if CONFIG_APP_SPP_LE

#define LOCAL_MTU        512
#define SEND_CBUF_SIZE   (2 * (ATT_PACKET_HEAD_SIZE + LOCAL_MTU))
#define ADV_INTERVAL     160                        /* x 0.625 ms = 100 ms */

/* attribute handles (the table below) */
#define H_GAP_NAME       0x0003
#define H_SC_CCC         0x0007
#define H_FA02           0x000a
#define H_FA03           0x000c
#define H_FA03_CCC       0x000d
#define H_AE01           0x0010
#define H_AE02           0x0012
#define H_AE02_CCC       0x0013

/* attribute table, in the SDK's format: size(16) flags(16) handle(16) uuid(16) value...
 * flags: low byte = properties (02 read, 04 write without response, 08 write, 10 notify, 20 indicate),
 * 0x0100 = handled by the callbacks below */
static const uint8_t profile[] = {
    /* 0x0001 primary service 1800 (GAP) */
    0x0a, 0x00, 0x02, 0x00, 0x01, 0x00, 0x00, 0x28, 0x00, 0x18,
    /* 0x0002 characteristic 2a00 (device name), read */
    0x0d, 0x00, 0x02, 0x00, 0x02, 0x00, 0x03, 0x28, 0x02, 0x03, 0x00, 0x00, 0x2a,
    0x08, 0x00, 0x02, 0x01, 0x03, 0x00, 0x00, 0x2a,
    /* 0x0004 primary service 1801 (GATT) */
    0x0a, 0x00, 0x02, 0x00, 0x04, 0x00, 0x00, 0x28, 0x01, 0x18,
    /* 0x0005 characteristic 2a05 (service changed), indicate */
    0x0d, 0x00, 0x02, 0x00, 0x05, 0x00, 0x03, 0x28, 0x20, 0x06, 0x00, 0x05, 0x2a,
    0x08, 0x00, 0x20, 0x00, 0x06, 0x00, 0x05, 0x2a,
    0x0a, 0x00, 0x0a, 0x01, 0x07, 0x00, 0x02, 0x29, 0x00, 0x00,
    /* 0x0008 primary service 00fa (the panel's commands) */
    0x0a, 0x00, 0x02, 0x00, 0x08, 0x00, 0x00, 0x28, 0xfa, 0x00,
    /* 0x0009 characteristic fa02, write | write without response */
    0x0d, 0x00, 0x02, 0x00, 0x09, 0x00, 0x03, 0x28, 0x0c, 0x0a, 0x00, 0x02, 0xfa,
    0x08, 0x00, 0x0c, 0x01, 0x0a, 0x00, 0x02, 0xfa,
    /* 0x000b characteristic fa03, notify */
    0x0d, 0x00, 0x02, 0x00, 0x0b, 0x00, 0x03, 0x28, 0x10, 0x0c, 0x00, 0x03, 0xfa,
    0x08, 0x00, 0x10, 0x00, 0x0c, 0x00, 0x03, 0xfa,
    0x0a, 0x00, 0x0a, 0x01, 0x0d, 0x00, 0x02, 0x29, 0x00, 0x00,
#if RCSP_BTMATE_EN
    /* 0x000e primary service ae00 (JieLi's update) */
    0x0a, 0x00, 0x02, 0x00, 0x0e, 0x00, 0x00, 0x28, 0x00, 0xae,
    /* 0x000f characteristic ae01, write | write without response */
    0x0d, 0x00, 0x02, 0x00, 0x0f, 0x00, 0x03, 0x28, 0x0c, 0x10, 0x00, 0x01, 0xae,
    0x08, 0x00, 0x0c, 0x01, 0x10, 0x00, 0x01, 0xae,
    /* 0x0011 characteristic ae02, notify */
    0x0d, 0x00, 0x02, 0x00, 0x11, 0x00, 0x03, 0x28, 0x10, 0x12, 0x00, 0x02, 0xae,
    0x08, 0x00, 0x10, 0x00, 0x12, 0x00, 0x02, 0xae,
    0x0a, 0x00, 0x0a, 0x01, 0x13, 0x00, 0x02, 0x29, 0x00, 0x00,
#endif
    0x00, 0x00,
};

static u16 con_handle;
static u8  ble_boosted;
static char ble_name[20];
static u8 adv_data[ADV_RSP_PACKET_MAX], rsp_data[ADV_RSP_PACKET_MAX];
static adv_cfg_t adv_config;

static const struct conn_update_param_t fast_conn_params[] = {
    { 6,  12, 0, 400 },                             /* 7.5 - 15 ms, latency 0, timeout 4 s */
    { 12, 24, 0, 400 },                             /* 15 - 30 ms fallback */
};

static uint16_t att_read(hci_con_handle_t conn, uint16_t handle, uint16_t offset, uint8_t *buffer, uint16_t size)
{
    uint16_t len = 0;
    switch (handle) {
    case H_GAP_NAME:
        len = (uint16_t)strlen(ble_name);
        if (offset >= len || offset + size > len) break;
        if (buffer) { memcpy(buffer, &ble_name[offset], size); len = size; }
        break;
    case H_SC_CCC:
    case H_FA03_CCC:
#if RCSP_BTMATE_EN
    case H_AE02_CCC:
#endif
        if (buffer) { buffer[0] = ble_gatt_server_characteristic_ccc_get(conn, handle); buffer[1] = 0; }
        len = 2;
        break;
    default:
        break;
    }
    return len;
}

static int att_write(hci_con_handle_t conn, uint16_t handle, uint16_t mode, uint16_t offset, uint8_t *buffer, uint16_t size)
{
    switch (handle) {
    case H_FA02:
        oipc_link_rx(buffer, size);
        break;
    case H_SC_CCC:
    case H_FA03_CCC:
        ble_gatt_server_characteristic_ccc_set(conn, handle, buffer[0]);
        break;
#if RCSP_BTMATE_EN
    case H_AE02_CCC:
        ble_op_latency_skip(conn, 0xffff);
        ble_gatt_server_set_update_send(conn, H_AE02, ATT_OP_AUTO_READ_CCC);
        ble_gatt_server_characteristic_ccc_set(conn, handle, buffer[0]);
        break;
    case H_AE01:
        ble_gatt_server_receive_update_data(NULL, buffer, size);
        break;
#endif
    default:
        break;
    }
    return 0;
}

static int ble_event(int event, u8 *packet, u16 size, u8 *ext_param)
{
    switch (event) {
    case GATT_COMM_EVENT_CONNECTION_COMPLETE:
        con_handle = little_endian_read_16(packet, 0);
        ble_boosted = 0;
        oipc_link_reset();
        break;
    case GATT_COMM_EVENT_DISCONNECT_COMPLETE:
        if (con_handle == little_endian_read_16(packet, 0)) con_handle = 0;
        ble_boosted = 0;
        oipc_link_reset();
        oipc_update_ended();                        /* an update can't go on without the link */
        break;
    default:
        break;
    }
    return 0;
}

static const gatt_server_cfg_t server_cfg = {
    .att_read_cb = &att_read,
    .att_write_cb = &att_write,
    .event_packet_handler = &ble_event,
};

static gatt_ctrl_t gatt_control = {
    .mtu_size = LOCAL_MTU,
    .cbuffer_size = SEND_CBUF_SIZE,
    .multi_dev_flag = 0,
    .server_config = &server_cfg,
    .client_config = NULL,
    .sm_config = NULL,
    .hci_cb_packet_handler = NULL,
};

void oipc_ble_notify(const uint8_t *data, unsigned len)
{
    u16 h = con_handle;
    if (!h || !ble_gatt_server_characteristic_ccc_get(h, H_FA03_CCC) || !ble_comm_att_check_send(h, len)) return;
    ble_comm_att_send_data(h, H_FA03, (u8 *)data, len, ATT_OP_AUTO_READ_CCC);
}

int oipc_ble_connected(void) { return con_handle != 0; }

void oipc_ble_boost(void)
{
    u16 h = con_handle;
    if (!h || ble_boosted) return;
    ble_boosted = 1;
#if CONFIG_BLE_HIGH_SPEED
    ble_comm_set_connection_data_length(h, 251, 2120);
    ble_comm_set_connection_data_phy(h, CONN_SET_2M_PHY, CONN_SET_2M_PHY, CONN_SET_PHY_OPTIONS_NONE);
#endif
    ble_gatt_server_connetion_update_request(h, fast_conn_params,
                                             sizeof(fast_conn_params) / sizeof(fast_conn_params[0]));
}

#if RCSP_BTMATE_EN
static const char jl_tag[] = { 0xd6, 0x05, 0x08, 0x00, 'J', 'L', 'A', 'I', 'S', 'D', 'K' };   /* JieLi's app finds it */
#endif

/* The stock firmware's manufacturer data (company 0x5254): 00 72, the IDs the iPixel Color app picks update files
   by (CID 0001, PID), then on some models a byte we don't know and the model byte (seen on real panels, issue #1) */
#if BOARD_FAMILY == 11
static const u8 vendor_ids[] = { 0x54, 0x52, 0x00, 0x72, 0x00, 0x22, 0x01 };
#elif BOARD_FAMILY == 17
static const u8 vendor_ids[] = { 0x54, 0x52, 0x00, 0x72, 0x00, 0x01, 0x06, 0x00, 0x82 };
#elif BOARD_FAMILY == 18
static const u8 vendor_ids[] = { 0x54, 0x52, 0x00, 0x72, 0x00, 0x01, 0x07, 0x02, 0x84 };
#elif BOARD_FAMILY == 24
static const u8 vendor_ids[] = { 0x54, 0x52, 0x00, 0x72, 0x00, 0x01, 0x10 };
#else                                               /* 23 (the 192 x 32's Bluetooth chip advertises by itself) */
static const u8 vendor_ids[] = { 0x54, 0x52, 0x00, 0x72, 0x00, 0x01, 0x0f };
#endif

static void adv_setup(void)
{
    u8 off = 0;
    off += make_eir_packet_val(&adv_data[off], off, HCI_EIR_DATATYPE_FLAGS, FLAGS_GENERAL_DISCOVERABLE_MODE | FLAGS_EDR_NOT_SUPPORTED, 1);
    off += make_eir_packet_val(&adv_data[off], off, HCI_EIR_DATATYPE_COMPLETE_16BIT_SERVICE_UUIDS, 0x00FA, 2);
    off += make_eir_packet_data(&adv_data[off], off, HCI_EIR_DATATYPE_COMPLETE_LOCAL_NAME, (void *)ble_name, strlen(ble_name));
    adv_config.adv_data_len = off;
    adv_config.adv_data = adv_data;

    off = 0;                                        /* the scan response: no room left in the advertisement */
    off += make_eir_packet_data(&rsp_data[off], off, HCI_EIR_DATATYPE_MANUFACTURER_SPECIFIC_DATA, (void *)vendor_ids, sizeof vendor_ids);
#if RCSP_BTMATE_EN
    off += make_eir_packet_data(&rsp_data[off], off, HCI_EIR_DATATYPE_MANUFACTURER_SPECIFIC_DATA, (void *)jl_tag, sizeof jl_tag);
#endif
    adv_config.rsp_data_len = off;
    adv_config.rsp_data = rsp_data;

    adv_config.adv_interval = ADV_INTERVAL;
    adv_config.adv_auto_do = 1;
    adv_config.adv_type = ADV_IND;
    adv_config.adv_channel = ADV_CHANNEL_ALL;
    memset(adv_config.direct_address_info, 0, 7);
    ble_gatt_server_set_adv_config(&adv_config);
}

void bt_ble_before_start_init(void)
{
    oipc_start();                                   /* the app task (oipc_main.c), once */
    ble_comm_init(&gatt_control);
}

void bt_ble_init(void)
{
    static const char hex[] = "0123456789ABCDEF";
    u8 mac[6] = {0};
    le_controller_get_mac(mac);
    memcpy(ble_name, "LED_BLE_", 8);               /* + the address's last four bytes, as stock: LED_BLE_01E5616F */
    for (unsigned i = 0; i < 4u; i++) {
        ble_name[8 + 2 * i] = hex[mac[3 - i] >> 4];
        ble_name[9 + 2 * i] = hex[mac[3 - i] & 15u];
    }
    ble_name[16] = 0;
    ble_comm_set_config_name(ble_name, 0);
    con_handle = 0;
    ble_gatt_server_set_profile(profile, sizeof profile);
    adv_setup();
    ble_module_enable(1);
}

void bt_ble_exit(void)
{
    ble_module_enable(0);
    ble_comm_exit();
}

void ble_module_enable(u8 en) { ble_comm_module_enable(en); }

void trans_disconnect(void)
{
    if (con_handle) ble_comm_disconnect(con_handle);
}

#endif
