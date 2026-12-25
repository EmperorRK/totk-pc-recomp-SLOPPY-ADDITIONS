// Temperature, power, clock and load of the GPU from its maker's own library, where the driver installed one.
#pragma once

typedef struct { float load_pct, temp_c, power_w, clock_mhz, vram_used_mb, vram_total_mb; } GpuSensors;   // -1: not given

// Finds the library that knows the GPU with this name (and PCI bus; -1: unknown). Once; later calls return at once.
void gpu_sensors_open(const char *name, int pci_bus);
void gpu_sensors_read(GpuSensors *out);
