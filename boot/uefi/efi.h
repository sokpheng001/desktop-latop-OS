/*
 * Project: OS-001
 * Date: 2026-12-01
 * Authors: kwan, oda, sokpheng001
 *
 * The parts of UEFI the OS-001 loader uses, written from the "Unified Extensible
 * Firmware Interface (UEFI) Specification", version 2.10 (section numbers refer to it).
 * x86_64 UEFI code uses the Microsoft calling convention, which the loader's compiler
 * target (x86_64 Windows/COFF) makes the default; strings are UCS-2 (16-bit).
 */

#ifndef OS001_BOOT_EFI_H
#define OS001_BOOT_EFI_H

#include "types.h"

typedef u64 efi_status;
typedef void *efi_handle;
typedef u16 efi_char16;

/* Status codes (Appendix D): errors have the top bit set. */
#define EFI_SUCCESS	     0ull
#define EFI_ERROR_BIT	     (1ull << 63)
#define EFI_BUFFER_TOO_SMALL (EFI_ERROR_BIT | 5)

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

#define EFI_CONVENTIONAL_MEMORY 7u /* free RAM */
#define EFI_PAGE_SIZE		4096ull

/* Boot Services table (4.4): function pointers in the order the specification lists. */
struct efi_boot_services {
	struct efi_table_header hdr;
	void *raise_tpl;
	void *restore_tpl;
	void *allocate_pages;
	void *free_pages;
	efi_status (*get_memory_map)(u64 *map_size, struct efi_memory_descriptor *map, u64 *map_key,
				     u64 *descriptor_size, u32 *descriptor_version);
	void *allocate_pool;
	void *free_pool;
	void *create_event;
	void *set_timer;
	void *wait_for_event;
	void *signal_event;
	void *close_event;
	void *check_event;
	void *install_protocol_interface;
	void *reinstall_protocol_interface;
	void *uninstall_protocol_interface;
	void *handle_protocol;
	void *reserved;
	void *register_protocol_notify;
	void *locate_handle;
	void *locate_device_path;
	void *install_configuration_table;
	void *load_image;
	void *start_image;
	void *exit;
	void *unload_image;
	void *exit_boot_services;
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
	void *locate_protocol;
	void *install_multiple_protocol_interfaces;
	void *uninstall_multiple_protocol_interfaces;
	void *calculate_crc32;
	void *copy_mem;
	void *set_mem;
	void *create_event_ex;
};

/* System Table (4.3): what the firmware hands the loader. */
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
	void *configuration_table;
};

#endif /* OS001_BOOT_EFI_H */
