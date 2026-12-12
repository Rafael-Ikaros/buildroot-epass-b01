#!/bin/bash
# Post-patch script to add B0.1 SSD2828 support to U-Boot
UBOOT_DIR="${1:-output/build/uboot-2020.07}"
SRC_FILE="${UBOOT_DIR}/board/sunxi/srgn_st7701.c"

if [ ! -f "$SRC_FILE" ]; then
    echo "Warning: srgn_st7701.c not found at $SRC_FILE"
    exit 0
fi

echo "Applying B0.1 SSD2828 support..."

if grep -q "ssd2828_init_b01" "$SRC_FILE"; then
    echo "Already patched"
    exit 0
fi

# Use sed to insert code after line with SSD2828_LP_CLK_KHZ
sed -i '/#define SSD2828_LP_CLK_KHZ.*10000/a\
\
/* B0.1 SSD2828 support */\
struct srgn_ssd2828_b01 { struct srgn_gpio cs, sdi, sck, sdo, rst; u32 initialized; };\
\
static void ssd2828_send_bits_24bit(struct srgn_ssd2828_b01 *b, u32 val, int cnt) { int i; for (i = cnt - 1; i >= 0; i--) { srgn_gpio_set(&b->sck, 0); srgn_gpio_set(&b->sdi, !!(val & (1 << i))); udelay(1); srgn_gpio_set(&b->sck, 1); udelay(1); } }\
static void ssd2828_write_reg_addr(struct srgn_ssd2828_b01 *b, u8 reg) { srgn_gpio_set(&b->cs, 0); udelay(2); ssd2828_send_bits_24bit(b, 0x700000 | reg, 24); udelay(2); srgn_gpio_set(&b->cs, 1); udelay(2); }\
static void ssd2828_write_reg_data(struct srgn_ssd2828_b01 *b, u16 data) { srgn_gpio_set(&b->cs, 0); udelay(2); ssd2828_send_bits_24bit(b, 0x720000 | data, 24); udelay(2); srgn_gpio_set(&b->cs, 1); udelay(2); }\
static void ssd2828_write_reg(struct srgn_ssd2828_b01 *b, u8 reg, u16 data) { ssd2828_write_reg_addr(b, reg); ssd2828_write_reg_data(b, data); }\
static void ssd2828_write_data_only(struct srgn_ssd2828_b01 *b, u16 data) { srgn_gpio_set(&b->cs, 0); udelay(2); ssd2828_send_bits_24bit(b, 0x720000 | data, 24); udelay(2); srgn_gpio_set(&b->cs, 1); udelay(2); }' "$SRC_FILE"

echo "Patch applied (basic structure)"
