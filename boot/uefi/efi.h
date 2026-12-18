/*
 * Project: Wyrm OS
 * Date: 2026-12-01
 * Authors: kwan, oda, sokpheng001
 *
 * The parts of UEFI the Wyrm OS loader uses, written from the "Unified Extensible
 * Firmware Interface (UEFI) Specification", version 2.10 (section numbers refer to it).
 * x86_64 UEFI code uses the Microsoft calling convention, which the loader's compiler
 * target (x86_64 Windows/COFF) makes the default; on AArch64 UEFI uses the standard
 * AArch64 calling convention, the default of aarch64 Windows/COFF too. Strings are UCS-2
 * (16-bit).
 */

#ifndef WYRM_BOOT_EFI_H
#define WYRM_BOOT_EFI_H

#include "types.h"

typedef u64 efi_status;
typedef void *efi_handle;
typedef u16 efi_char16;

/* Status codes (Appendix D): errors have the top bit set. */
#define EFI_SUCCESS	      0ull
#define EFI_ERROR_BIT	      (1ull << 63)
#define EFI_BUFFER_TOO_SMALL  (EFI_ERROR_BIT | 5)
#define EFI_INVALID_PARAMETER (EFI_ERROR_BIT | 2)

/* Protocols are identified by GUIDs (Appendix A). */
struct efi_guid {
	u32 data1;
	u16 data2;
	u16 data3;
	u8 data4[8];
};

/* AllocatePages (7.2): where, and as what type of memory. */
#define EFI_ALLOCATE_ANY_PAGES 0u /* anywhere */
#define EFI_ALLOCATE_ADDRESS   2u /* exactly at the given address */
#define EFI_LOADER_DATA	       2u /* memory type for what the loader allocates */

/* Every table starts with this header (4.2). */
struct efi_table_header {
	u64 signature;
	u32 revision; /* major << 16 | minor */
	u32 header_size;
	u32 crc32;
	u32 reserved;
};

/* Simple Text Output Protocol (12.4): only the functions the loader calls are typed. */
struct efi_simple_text_output {
	void *reset;
	efi_status (*output_string)(struct efi_simple_text_output *self, const efi_char16 *s);
	void *test_string;
	void *query_mode;
	void *set_mode;
	void *set_attribute;
	efi_status (*clear_screen)(struct efi_simple_text_output *self);
	void *set_cursor_position;
	void *enable_cursor;
	void *mode;
};

/* Memory map (7.2, GetMemoryMap). Read with the descriptor size the firmware returns. */
struct efi_memory_descriptor {
	u32 type;
	u32 pad;
	u64 physical_start;
	u64 virtual_start;
	u64 number_of_pages; /* 4 KiB pages */
	u64 attribute;
};

/* Memory types (7.2, EFI_MEMORY_TYPE). */
#define EFI_LOADER_CODE		1u
#define EFI_BOOT_SERVICES_CODE	3u
#define EFI_BOOT_SERVICES_DATA	4u
#define EFI_CONVENTIONAL_MEMORY 7u /* free RAM */
#define EFI_ACPI_RECLAIM_MEMORY 9u
#define EFI_ACPI_MEMORY_NVS	10u
#define EFI_PAGE_SIZE		4096ull

/* Boot Services table (4.4): function pointers in the order the specification lists. */
struct efi_boot_services {
	struct efi_table_header hdr;
	void *raise_tpl;
	void *restore_tpl;
	efi_status (*allocate_pages)(u32 type, u32 memory_type, u64 pages, u64 *address);
	void *free_pages;
	efi_status (*get_memory_map)(u64 *map_size, struct efi_memory_descriptor *map, u64 *map_key,
				     u64 *descriptor_size, u32 *descriptor_version);
	void *allocate_pool;
	efi_status (*free_pool)(void *buffer);
	void *create_event;
	void *set_timer;
	void *wait_for_event;
	void *signal_event;
	void *close_event;
	void *check_event;
	void *install_protocol_interface;
	void *reinstall_protocol_interface;
	void *uninstall_protocol_interface;
	efi_status (*handle_protocol)(efi_handle handle, const struct efi_guid *protocol,
				      void **interface);
	void *reserved;
	void *register_protocol_notify;
	void *locate_handle;
	void *locate_device_path;
	void *install_configuration_table;
	void *load_image;
	void *start_image;
	void *exit;
	void *unload_image;
	efi_status (*exit_boot_services)(efi_handle image, u64 map_key);
	void *get_next_monotonic_count;
	void *stall;
	efi_status (*set_watchdog_timer)(u64 timeout_seconds, u64 code, u64 data_size,
					 const efi_char16 *data);
	void *connect_controller;
	void *disconnect_controller;
	void *open_protocol;
	void *close_protocol;
	void *open_protocol_information;
	void *protocols_per_handle;
	void *locate_handle_buffer;
	efi_status (*locate_protocol)(const struct efi_guid *protocol, void *registration,
				      void **interface);
	void *install_multiple_protocol_interfaces;
	void *uninstall_multiple_protocol_interfaces;
	void *calculate_crc32;
	void *copy_mem;
	void *set_mem;
	void *create_event_ex;
};

/* System Table (4.3): what the firmware hands the loader. */
/* EFI_CONFIGURATION_TABLE (4.6): tables the firmware publishes, such as ACPI's. */
struct efi_configuration_table {
	struct efi_guid vendor_guid;
	void *vendor_table;
};

/* ACPI root pointers (4.6.1): ACPI 2.0 and later, and the ACPI 1.0 one. */
#define EFI_ACPI_20_TABLE_GUID                                                                     \
	{0x8868e871, 0xe4f1, 0x11d3, {0xbc, 0x22, 0x00, 0x80, 0xc7, 0x3c, 0x88, 0x81}}
#define EFI_ACPI_10_TABLE_GUID                                                                     \
	{0xeb9d2d30, 0x2d88, 0x11d3, {0x9a, 0x16, 0x00, 0x90, 0x27, 0x3f, 0xc1, 0x4d}}
/* A flattened device tree the firmware hands over (4.6.1, Devicetree Tables). */
#define EFI_DTB_TABLE_GUID                                                                         \
	{0xb1b621d5, 0xf19c, 0x41a5, {0x83, 0x0b, 0xd9, 0x15, 0x2c, 0x69, 0xaa, 0xe0}}

struct efi_system_table {
	struct efi_table_header hdr;
	const efi_char16 *firmware_vendor;
	u32 firmware_revision;
	efi_handle console_in_handle;
	void *con_in;
	efi_handle console_out_handle;
	struct efi_simple_text_output *con_out;
	efi_handle standard_error_handle;
	struct efi_simple_text_output *std_err;
	void *runtime_services;
	struct efi_boot_services *boot_services;
	u64 number_of_table_entries;
	struct efi_configuration_table *configuration_table;
};

/* Loaded Image Protocol (9.1): which device the loader itself was read from. */
#define EFI_LOADED_IMAGE_PROTOCOL_GUID                                                             \
	{0x5b1b31a1, 0x9562, 0x11d2, {0x8e, 0x3f, 0x00, 0xa0, 0xc9, 0x69, 0x72, 0x3b}}

struct efi_loaded_image {
	u32 revision;
	efi_handle parent_handle;
	struct efi_system_table *system_table;
	efi_handle device_handle;
	/* more fields follow that the loader does not use */
};

/* Device Path Protocol (10.2): the path of nodes that names a device. */
#define EFI_DEVICE_PATH_PROTOCOL_GUID                                                              \
	{0x09576e91, 0x6d3f, 0x11d2, {0x8e, 0x39, 0x00, 0xa0, 0xc9, 0x69, 0x72, 0x3b}}

/* Simple File System Protocol (13.4) and File Protocol (13.5). */
#define EFI_SIMPLE_FILE_SYSTEM_PROTOCOL_GUID                                                       \
	{0x964e5b22, 0x6459, 0x11d2, {0x8e, 0x39, 0x00, 0xa0, 0xc9, 0x69, 0x72, 0x3b}}

struct efi_file;

struct efi_simple_file_system {
	u64 revision;
	efi_status (*open_volume)(struct efi_simple_file_system *self, struct efi_file **root);
};

#define EFI_FILE_MODE_READ 1ull

struct efi_file {
	u64 revision;
	efi_status (*open)(struct efi_file *self, struct efi_file **file, const efi_char16 *name,
			   u64 mode, u64 attributes);
	efi_status (*close)(struct efi_file *self);
	void *delete_file;
	/* *size: bytes wanted in, bytes read out (0 at the end of the file). */
	efi_status (*read)(struct efi_file *self, u64 *size, void *buffer);
	/* more functions follow that the loader does not use */
};

/* Graphics Output Protocol (12.9): the screen as a linear framebuffer. */
#define EFI_GRAPHICS_OUTPUT_PROTOCOL_GUID                                                          \
	{0x9042a9de, 0x23dc, 0x4a38, {0x96, 0xfb, 0x7a, 0xde, 0xd0, 0x80, 0x51, 0x6a}}

/* Pixel formats (EFI_GRAPHICS_PIXEL_FORMAT). */
#define EFI_PIXEL_RGB_RESERVED_8BIT 0u /* bytes red, green, blue, unused */
#define EFI_PIXEL_BGR_RESERVED_8BIT 1u /* bytes blue, green, red, unused */

struct efi_gop_mode_info {
	u32 version;
	u32 horizontal_resolution;
	u32 vertical_resolution;
	u32 pixel_format;
	u32 pixel_masks[4];
	u32 pixels_per_scan_line;
};

struct efi_gop_mode {
	u32 max_mode;
	u32 mode;
	struct efi_gop_mode_info *info;
	u64 size_of_info;
	u64 frame_buffer_base;
	u64 frame_buffer_size;
};

struct efi_graphics_output {
	/* *info: allocated by the firmware (free it with FreePool), *size_of_info bytes. */
	efi_status (*query_mode)(struct efi_graphics_output *self, u32 mode, u64 *size_of_info,
				 struct efi_gop_mode_info **info);
	efi_status (*set_mode)(struct efi_graphics_output *self, u32 mode);
	void *blt;
	struct efi_gop_mode *mode;
};

/* EDID Active Protocol (12.9.3.2): the EDID of the display the GOP drives. */
#define EFI_EDID_ACTIVE_PROTOCOL_GUID                                                              \
	{0xbd8c1056, 0x9f36, 0x44ec, {0x92, 0xa8, 0xa6, 0x33, 0x7f, 0x81, 0x79, 0x86}}

struct efi_edid_active {
	u32 size_of_edid;
	u8 *edid; /* NULL if there is none */
};

#endif /* WYRM_BOOT_EFI_H */
