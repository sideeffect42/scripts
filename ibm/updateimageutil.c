/**
 * updateimageutil.c
 *
 * compile: cc -o updateimageutil updateimageutil.c
 *
 * USAGE:
 *
 *   ./updateimageutil [-v] [-l] -f update_image.img [-o output_directory [-n]]
 *
 * OPTIONS:
 *
 *   -f	UPDATE IMAGE FILE TO PROCESS
 *   		Path to the update image file which should be processed.
 *
 *   -l	LIST LIDS
 *   		List the LIDs in the update image.
 *
 *   -v	VERBOSE
 *   		Increase verbosity. List more detail about the structure of the
 *   		update image file.
 *
 *   -o	OUTPUT DIRECTORY
 *   		Extract the contents of the update image to the given output directory.
 *   		Files will be named "lid_%u.bin".
 *   		Existing files will be overwritten, to prevent cf. -n option.
 *
 *   -n	NO CLOBBER
 *   		Do not overwrite already existing files.
 *
 *
 * DISCLAIMER: THIS PROGRAM IS EXPERIMENTAL!
 *             This program is provided "as is" without any warranty whatsoever.
 *             While it tries to do some basic error checking it is not meant to
 *             be used on untrusted or malformed input files.
 *             There are many ways in which using it on such files will go up in
 *             flames and EAT YOUR DATA!
 *             You have been warned!
 *
 */

#include <stdlib.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <limits.h>
#include <string.h>
#include <unistd.h>

#define MIN(a, b) (a < b ? a : b)


// endian stuff

#include <arpa/inet.h>

typedef uint16_t __be16;
typedef uint32_t __be32;

#define be16(x) ntohs(x)
#define be32(x) ntohl(x)


// definitions
//
// these have been taken mostly from skiboot.
// https://github.com/open-power/skiboot/blob/master/hw/fsp/fsp-codeupdate.h et al.

/* Image magic number */
#define IMAGE_MAGIC_NUMBER 0x5549

/* Image header structure */
struct update_image_header {
	__be16 magic;
	__be16 version;
	__be32 package_size;
	__be32 crc;
	__be16 lid_index_offset;
	__be16 number_lids;
	__be16 package_flags;
	__be16 mi_keyword_size;
	char mi_keyword_data[40];
	__be16 ext_fw_id_size;
	/* Rest of the image data including ext fw id, sp flags */
	char data[];
};

/* LID size <= 16M */
#define LID_MAX_SIZE            0x1000000

/* LID index entry */
struct lid_index_entry {
	__be32 id;
	__be32 size;
	__be32 offset;
	__be32 crc;
};

/* SP flags */
#define FW_ONE_OFF_SP	0x80000000
#define FW_EMERGENCY_SP	0x40000000

/*
 * SP GA date
 *
 * sp_flag addr = header->data + header->ext_fw_id_size
 */
struct update_image_ga_date {
	__be32 sp_flag;
	char sp_ga_date[8];	/* YYYYMMDD */
};


/* FipS header */
struct fips_header {
	__be16 magic;
	__be16 version;
	__be32 lid_id;
	__be32 lid_date;	/* YYYYMMDD */
	__be16 lid_time;	/* HHMM */
	__be16 lid_class;
	__be32 crc;
	__be32 lid_size;	/* Number of bytes below header */
	__be32 header_size;
	uint8_t mtd_number;
	uint8_t valid;	/* 1 = valid, 0 = invalid */
	uint8_t reserved;
	uint8_t lid_info_size;
	char lid_info[64];	/* code level */
	__be32 update_date;	/* YYYYMMDD */
	__be16 update_time;	/* HHMM */
	__be16 phylum_len;
	uint8_t lid_phylum[];
};

/* Approximate LID size */
#define MASTER_LID_SIZE 0x5000

/*
 * Note:
 *  Doc indicates non-SP LIDs size is 0-8MB. However
 *  in reality marker LID size less than 4k. Allocating
 *  8k to give some breathing space.
 */
#define MARKER_LID_SIZE 0x00002000

/* Adjustment to get T side LIDs */
#define ADJUST_T_SIDE_LID_NO 0x8000

/* Common marker LID no */
#define P_COM_MARKER_LID_ID 0x80A00001
#define T_COM_MARKER_LID_ID (P_COM_MARKER_LID_ID | ADJUST_T_SIDE_LID_NO)

/*
 * Common marker LID structure
 *
 * Note that we are populating only required sections,
 * not all ADF sections in common marker LID.
 */
struct com_marker_header {
	__be32 version;
	__be32 MI_offset;	/* Offset to MI section */
	__be32 iseries_offset;
};

/* MI Keyword section */
struct com_marker_mi_section {
	__be32 MI_size;
	char mi_keyword[40];	/* MI Keyword */
	char lst_disrupt_fix_lvl[3];
	char skip[21];	/* Skip not interested fields */
	__be32 adf_offset;	/* Offset to ADF section */
};

/* Additional Data Fields */
struct com_marker_adf_sec {
	__be32 adf_cnt;	/* ADF count */
	char adf_data[];	/* ADF data */
};

/* ADF common header */
struct com_marker_adf_header {
	__be32 size;	/* Section size */
	__be32 name;	/* Section name */
};

/*
 * Service Pack Nomenclature ADF
 *
 * Service pack release name.
 */
#define ADF_NAME_SP 0x53504E4D	/* SPNM */
struct com_marker_adf_sp
{
	struct com_marker_adf_header header;
	__be32 sp_name_offset;	/* Offset from start of ADF */
	__be32 sp_name_size;
	__be32 skip[4];	/* Skip rest of fields */
};

/*
 * Firmware IP Protection ADF
 *
 * Service Pack flags and GA date.
 */
#define ADF_NAME_FW_IP 0x46495050	/* FIPP */
struct com_marker_fw_ip {
	struct com_marker_adf_header header;
	__be32 sp_flag_offset;	/* Offset from start of ADF */
	__be32 sp_flag_size;
	__be32 sp_ga_offset;	/* Offset from start of ADF*/
	__be32 sp_ga_size;
};

#define FIPS_MAGIC 0x0222
#define IMAGE_HEADER_INIT_LENGTH 4096


// functions

void decode_common_marker_lid(void *lid, size_t lid_len) {
	struct com_marker_header *hdr = lid;
	printf("    Common Marker Version: %u\n", be32(hdr->version));

	// MI section
	struct com_marker_mi_section *mi = lid + be32(hdr->MI_offset);
	char mi_kwd[sizeof(mi->mi_keyword)] = {0};
	strncpy(mi_kwd, mi->mi_keyword, MIN(40, be32(mi->MI_size)));
	printf("    MI keyword: %.40s\n", mi_kwd);

	printf("    Last Disruptive Fix Level: %.3s\n", mi->lst_disrupt_fix_lvl);

	// ADF section
	struct com_marker_adf_sec *adf_sec = lid + be32(mi->adf_offset);

	printf("\n");
	printf("    ADF sections:\n");
	struct com_marker_adf_header *adf_hdr = (struct com_marker_adf_header *)adf_sec->adf_data;
	for (uint32_t i = 0; i < be32(adf_sec->adf_cnt); ++i) {
		// iterate over ADF sections
		printf("      %.4s:\n", (const char *)(&adf_hdr->name));
		switch (be32(adf_hdr->name)) {
		case ADF_NAME_FW_IP:
			// decode Firmware IP Protection ADF
			struct com_marker_fw_ip *fwip = (struct com_marker_fw_ip *)adf_hdr;

			printf("        SP Flags:");
			if (4 == be32(fwip->sp_flag_size)) {
				uint32_t fwip_sp_flag = be32(*(uint32_t *)((void *)fwip + be32(fwip->sp_flag_offset)));
				if (fwip_sp_flag & FW_ONE_OFF_SP) {
					printf(" FW_ONE_OFF_SP");
				}
				if (fwip_sp_flag & FW_EMERGENCY_SP) {
					printf(" FW_EMERGENCY_SP");
				}
			} else {
				printf("?");
			}
			printf("\n");

			char *sp_ga_date = strndup(((void *)fwip + be32(fwip->sp_ga_offset)), be32(fwip->sp_ga_size));
			printf("        SP GA: %s\n", sp_ga_date);
			free(sp_ga_date);
			break;
		case ADF_NAME_SP:
			// decode SPNM section
			struct com_marker_adf_sp *spnm = (struct com_marker_adf_sp *)adf_hdr;
			char *spnm_name = strndup(((void *)spnm + be32(spnm->sp_name_offset)), be32(spnm->sp_name_size));
			printf("        Name: %s\n", spnm_name);
			free(spnm_name);
			break;
		default:
			printf("        cannot decode section.\n");
			break;
		}

		// next
		adf_hdr = (void *)adf_hdr + be32(adf_hdr->size);
	}

	// TODO: iseries_offset??
}

int dump_lid_payload(void *lid, size_t lid_len, const char *output_path) {
	int rc = 0;
	FILE *outfp = fopen(output_path, "w");

	if (NULL == outfp) {
		perror("fopen");
		return 1;
	}

	struct fips_header *fips_hdr = lid;

	for (size_t off = be32(fips_hdr->header_size); off < lid_len;) {
		size_t written = fwrite(lid+off, 1, MIN(4096, lid_len-off), outfp);
		if (0 >= written) {
			rc = 1;
			break;
		}
		off += written;
	}

  ret:
	fclose(outfp);

	return rc;
}

struct ui_proc_options {
	bool list_lids;
	bool verbose;
	bool save_lids;
	const char *output_directory;
	bool output_clobber;
};

int proc_update_image(const char *image_path, const struct ui_proc_options *opts) {
	int rc = EXIT_SUCCESS;
	FILE *fp;

	if (NULL == (fp = fopen(image_path, "rb"))) {
		perror(image_path);
		fprintf(stderr, "ERROR: could not open image file\n");
		rc = EXIT_FAILURE;
		goto script_exit;
	}

	struct update_image_header *image_hdr = malloc(IMAGE_HEADER_INIT_LENGTH);
	if (NULL == image_hdr) {
		perror("malloc");
		rc = EXIT_FAILURE;
		goto end_processing;
	}

	size_t hdr_bytes_read = fread(image_hdr, 1, IMAGE_HEADER_INIT_LENGTH, fp);
	if (hdr_bytes_read < (sizeof(struct update_image_header) + 512)) {  // header + at least some data
		if (feof(fp)) {
			fprintf(stderr, "ERROR: file is too short to be an update image file.\n");
			rc = EXIT_FAILURE;
			goto end_processing;
		} else if (ferror(fp)) {
			fprintf(stderr, "ERROR: reading update image: %s\n", strerror(ferror(fp)));
			rc = EXIT_FAILURE;
			goto end_processing;
		}
	}

	// check magic
	if (IMAGE_MAGIC_NUMBER != be16(image_hdr->magic)) {
		fprintf(stderr, "invalid magic. Is this an IBM firmware image?\n");
		rc = EXIT_FAILURE;
		goto end_processing;
	}

	struct update_image_ga_date *image_ga_date = ((void *)image_hdr->data + image_hdr->ext_fw_id_size);

	if (opts->verbose) {
		printf("Image header information:\n");
		printf("  Image version: %u\n", be16(image_hdr->version));
		printf("  Package size: %u bytes\n", be32(image_hdr->package_size));
		printf("  CRC: %08x\n", be32(image_hdr->crc));
		//printf("  LID Index Offset: 0x%x\n", be16(image_hdr->lid_index_offset));
		printf("  #LIDs: %u\n", be16(image_hdr->number_lids));
		//printf("  Package flags: %x\n", be16(image_hdr->package_flags));
		char mi_keyword_data[40] = {0};
		strncpy(mi_keyword_data, image_hdr->mi_keyword_data, image_hdr->mi_keyword_size);
		printf("  MI keyword: %.40s\n", mi_keyword_data);
		{
			uint16_t ext_fw_id_len = be16(image_hdr->ext_fw_id_size);
			char *ext_fw_id = calloc(ext_fw_id_len+1, 1);
			if (NULL != ext_fw_id) {
				strncpy(ext_fw_id, image_hdr->data, ext_fw_id_len);
				printf("  Extended firmware ID: %s\n", ext_fw_id);
				free(ext_fw_id);
			} else {
				printf("  Extended firmware ID: ?\n");
			}
		}

		printf("  GA flags:");
		if (image_ga_date->sp_flag & FW_ONE_OFF_SP) {
			printf(" FW_ONE_OFF_SP");
		}
		if (image_ga_date->sp_flag & FW_EMERGENCY_SP) {
			printf(" FW_EMERGENCY_SP");
		}
		printf("\n");
		printf("  GA date: %.8s\n", image_ga_date->sp_ga_date);

		printf("\n");
	}

	// process LIDs
	if (opts->list_lids) {
		printf("LIDs:\n");
	}
	struct lid_index_entry *idx_entries = ((void *)image_hdr + be16(image_hdr->lid_index_offset));
	for (uint16_t i = 0; i < be16(image_hdr->number_lids); ++i) {
		struct lid_index_entry *idx_entry = (idx_entries + i);
		uint32_t lid_id = be32(idx_entry->id);

		if (opts->list_lids) {
			printf("  %u:\n", i);
			printf("    ID: %08x", lid_id);
			if (P_COM_MARKER_LID_ID == lid_id) {
				printf(" (common marker P-side)");
			} else if (T_COM_MARKER_LID_ID == lid_id) {
				printf(" (common marker T-side)");
			}
			printf("\n");
			printf("    Size: %u\n", be32(idx_entry->size));
			printf("    Offset: 0x%x\n", be32(idx_entry->offset));
			printf("    CRC: %08x\n", be32(idx_entry->crc));
		}

		if (be32(idx_entry->size) > LID_MAX_SIZE) {
			fprintf(stderr, "LID %08x is too big!\n", lid_id);
			rc = EXIT_FAILURE;
			continue;
		}

		size_t lid_len = be32(idx_entry->size);
		void *lid = malloc(lid_len);

		if (NULL == lid) {
			perror("malloc");
			rc = EXIT_FAILURE;
			continue;
		}
		if (fseek(fp, be32(idx_entry->offset), SEEK_SET)) {
			perror("seek");
			rc = EXIT_FAILURE;
			goto lid_cont;
		}
		if (be32(idx_entry->size) > fread(lid, 1, be32(idx_entry->size), fp)) {
			fprintf(stderr, "Could not read LID %08x, EOF encountered.\n", lid_id);
			rc = EXIT_FAILURE;
			goto lid_cont;
		}

		struct fips_header *fips_hdr = lid;

		if (FIPS_MAGIC != be16(fips_hdr->magic)) {
			fprintf(stderr, "FIPS magic invalid.\n");
			rc = EXIT_FAILURE;
			goto lid_cont;
		}
		if (be32(fips_hdr->lid_id) != be32(idx_entry->id)) {
			fprintf(stderr, "unexpected LID ID received.\n");
			rc = EXIT_FAILURE;
			goto lid_cont;
		}

		if (opts->list_lids && opts->verbose) {
			printf("    FIPS version: %u\n", be16(fips_hdr->version));
			printf("    LID date/time: %08x %04x\n", be32(fips_hdr->lid_date), be16(fips_hdr->lid_time));
			// TODO: try to decode??
			printf("    LID class: %x\n", be16(fips_hdr->lid_class));
			/* printf("    Header size: %u\n", be32(fips_hdr->header_size)); */
			printf("    MTD number: %u\n", fips_hdr->mtd_number);
			printf("    Valid: %s\n", (fips_hdr->valid ? "yes" : "no"));
			char lid_info[64] = {0};
			strncpy(lid_info, fips_hdr->lid_info, fips_hdr->lid_info_size);
			printf("    LID info: %.64s\n", lid_info);
			printf("    Update date/time: %08x %04x\n", be32(fips_hdr->update_date), be16(fips_hdr->update_time));
			printf("    phylum:");
			for (uint16_t phylum_id = 0; phylum_id < be16(fips_hdr->phylum_len); ++phylum_id) {
				printf(" %02x", fips_hdr->lid_phylum[phylum_id]);
			}
			printf("\n");
		}

		if (!fips_hdr->valid) {
			goto lid_cont;
		}

		if (opts->list_lids) {
			printf("\n");
			if (P_COM_MARKER_LID_ID == lid_id || T_COM_MARKER_LID_ID == lid_id) {
				decode_common_marker_lid(lid+be32(fips_hdr->header_size), lid_len-be32(fips_hdr->header_size));
			} else if (opts->verbose) {
				printf("    Payload: 0x%08x - 0x%08x\n",
					(be32(idx_entry->offset) + be32(fips_hdr->header_size)),
					(be32(idx_entry->offset) + be32(idx_entry->size)));
			}
		}

		if (NULL != opts->output_directory) {
			// TODO: check if path is too long
			char out_path[PATH_MAX+1] = "";
			snprintf(out_path, PATH_MAX, "%s/lid_%u.bin", opts->output_directory, i);
			out_path[PATH_MAX] = '\0';

			if (!opts->output_clobber && 0 == access(out_path, F_OK)) {
				printf("skipping extraction. Path exists: %s\n", out_path);
				goto skip_extract;
			}
			if (opts->verbose) {
				printf("Extracting LID %08x to to: %s\n", lid_id, out_path);
			}
			dump_lid_payload(lid, lid_len, out_path);
		  skip_extract:
		}
	  lid_cont:
		free(lid);
	}

  end_processing:
	fclose(fp);

  script_exit:
	return rc;
}

int main(int argc, char *argv[]) {
	const char *image_file = NULL;
	struct ui_proc_options opts = {
		.list_lids = false,
		.verbose = false,
		.save_lids = false,
		.output_directory = NULL,
		.output_clobber = true,
	};

	int opt;
	while (-1 != (opt = getopt(argc, argv, "f:o:lvn"))) {
		switch (opt) {
		case 'f':
			image_file = optarg;
			break;
		case 'l':
			opts.list_lids = true;
			break;
		case 'n':
			opts.output_clobber = false;
			break;
		case 'o':
			while ('/' == optarg[strlen(optarg)-1]) {
				optarg[strlen(optarg)-1] = '\0';
			}
			opts.output_directory = optarg;
			opts.save_lids = true;
			break;
		case 'v':
			opts.verbose = true;
			break;
		default: /* ? */
			goto usage;
		}
	}

	if (NULL == image_file) {
		goto usage;
	}

	if (NULL != opts.output_directory) {
		// check if the directory exists and is writable
		if (access(opts.output_directory, W_OK)) {
			perror(opts.output_directory);
			fprintf(stderr, "ERROR: cannot extract!\n");
			return EXIT_FAILURE;
		}
	}

	return proc_update_image(image_file, &opts);

  usage:
	fprintf(stderr, "usage: %s [-v] [-l] -f update_image.img [-o output_directory [-n]]\n", argv[0]);
	return 2;
}
