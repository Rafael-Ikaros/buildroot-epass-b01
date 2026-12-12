#!/bin/bash
# Quick check script to verify B0.1 + LCD10 build artifacts

echo "=== Checking B0.1 Build Artifacts ==="
echo ""

# Check base DTB
if [ -f "output/images/dt/base/devicetree-B0.1.dtb" ]; then
    echo "✓ B0.1 base DTB exists"
    ls -lh output/images/dt/base/devicetree-B0.1.dtb
else
    echo "✗ B0.1 base DTB NOT FOUND"
fi
echo ""

# Check LCD10 screen overlay
if [ -f "output/images/dt/screen/lcd10.dtbo" ]; then
    echo "✓ LCD10 screen overlay exists"
    ls -lh output/images/dt/screen/lcd10.dtbo
else
    echo "✗ LCD10 screen overlay NOT FOUND"
fi
echo ""

# Check FIT image contents
if [ -f "output/images/dtbs.itb" ]; then
    echo "✓ DTBs FIT image exists"
    echo ""
    echo "Checking for fdt-base-B0.1 in FIT image:"
    if dumpimage -l output/images/dtbs.itb 2>/dev/null | grep -q "fdt-base-B0.1"; then
        echo "  ✓ fdt-base-B0.1 found in FIT image"
    else
        echo "  ✗ fdt-base-B0.1 NOT in FIT image"
    fi
    
    echo ""
    echo "Checking for fdt-screen-LCD10 in FIT image:"
    if dumpimage -l output/images/dtbs.itb 2>/dev/null | grep -q "fdt-screen-LCD10"; then
        echo "  ✓ fdt-screen-LCD10 found in FIT image"
    else
        echo "  ✗ fdt-screen-LCD10 NOT in FIT image"
    fi
else
    echo "✗ DTBs FIT image NOT FOUND (build may not be complete)"
fi
echo ""

# Check boot.itb
if [ -f "output/images/boot.itb" ]; then
    echo "✓ boot.itb exists"
    ls -lh output/images/boot.itb
else
    echo "✗ boot.itb NOT FOUND"
fi
echo ""

# Check NAND u-boot image
if [ -f "output/images/u-boot-sunxi-with-nand-spl.bin" ]; then
    echo "✓ NAND u-boot image exists"
    ls -lh output/images/u-boot-sunxi-with-nand-spl.bin
else
    echo "✗ NAND u-boot image NOT FOUND"
fi
echo ""

echo "=== Check Complete ==="
