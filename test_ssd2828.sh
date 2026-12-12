#!/bin/sh
# Quick test script for SSD2828 initialization
# Run this on the target device to test display

echo "=== SSD2828 Quick Test ==="

BASE=128
RST=$((BASE + 4))
CS=$((BASE + 7))
SDI=$((BASE + 8))
SCK=$((BASE + 9))
SDO=$((BASE + 10))

# Export GPIOs
for pin in $RST $CS $SDI $SCK; do
    echo $pin > /sys/class/gpio/export 2>/dev/null
    echo out > /sys/class/gpio/gpio$pin/direction
    echo 1 > /sys/class/gpio/gpio$pin/value
done

echo $SDO > /sys/class/gpio/export 2>/dev/null
echo in > /sys/class/gpio/gpio$SDO/direction

send_bits() {
    val=$1
    cnt=$2
    i=$((cnt - 1))
    while [ $i -ge 0 ]; do
        echo 0 > /sys/class/gpio/gpio$SCK/value
        bit=$(( (val >> i) & 1 ))
        echo $bit > /sys/class/gpio/gpio$SDI/value
        echo 1 > /sys/class/gpio/gpio$SCK/value
        i=$((i - 1))
    done
}

write_reg() {
    reg=$1
    data=$2
    echo 0 > /sys/class/gpio/gpio$CS/value
    send_bits $((0x700000 | reg)) 24
    echo 1 > /sys/class/gpio/gpio$CS/value
    
    echo 0 > /sys/class/gpio/gpio$CS/value
    send_bits $((0x720000 | data)) 24
    echo 1 > /sys/class/gpio/gpio$CS/value
}

write_data() {
    echo 0 > /sys/class/gpio/gpio$CS/value
    send_bits $((0x720000 | $1)) 24
    echo 1 > /sys/class/gpio/gpio$CS/value
}

read_reg() {
    reg=$1
    echo 0 > /sys/class/gpio/gpio$CS/value
    send_bits $((0x700000 | reg)) 24
    echo 1 > /sys/class/gpio/gpio$CS/value
    
    echo 0 > /sys/class/gpio/gpio$CS/value
    send_bits 0x73 8
    
    res=0
    i=0
    while [ $i -lt 16 ]; do
        echo 0 > /sys/class/gpio/gpio$SCK/value
        echo 1 > /sys/class/gpio/gpio$SCK/value
        b=$(cat /sys/class/gpio/gpio$SDO/value)
        res=$(( (res << 1) | b ))
        i=$((i + 1))
    done
    echo 1 > /sys/class/gpio/gpio$CS/value
    printf "0x%04X" $res
}

echo "Resetting..."
echo 0 > /sys/class/gpio/gpio$RST/value
usleep 10000
echo 1 > /sys/class/gpio/gpio$RST/value
usleep 10000

echo "Reading chip ID..."
ID=$(read_reg 0xB0)
echo "Chip ID: $ID"

if [ "$ID" != "0x2828" ]; then
    echo "ERROR: Wrong chip ID! Check connections."
    exit 1
fi

echo "Configuring..."
write_reg 0xB1 0x0614
write_reg 0xB2 0x1646
write_reg 0xB3 0x1046
write_reg 0xB4 800
write_reg 0xB5 1280
write_reg 0xB6 0xA009
write_reg 0xDB 0x0098
write_reg 0xDE 0x0003
write_reg 0xB7 0x0302
write_reg 0xBA 0xC45E
write_reg 0xB8 0x0000
write_reg 0xBB 0x0007
write_reg 0xB9 0x0001
usleep 150000

echo "Sleep Out..."
write_reg 0xB7 0x0302
write_reg 0xBC 0x0001
write_reg 0xBF 0x0011
usleep 150000

echo "Display On..."
write_reg 0xBC 0x0001
write_reg 0xBF 0x0029
usleep 200000

echo "Unlocking ILI9881..."
write_reg 0xB7 0x0702
write_reg 0xC0 0x0000
write_reg 0xBC 0x0004
write_reg 0xBF 0x98FF
write_data 0x0181

write_reg 0xB7 0x0302
write_reg 0xC0 0x0000
write_reg 0xBC 0x0002
write_reg 0xBF 0x0A22
usleep 10000

echo "Starting BIST..."
write_reg 0xB7 0x024B
write_reg 0xEE 0x0600

echo "Done! Screen should show test pattern now."
