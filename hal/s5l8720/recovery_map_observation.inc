/* CPU evidence collected during the existing exact installed-R startup read.
 * It never supplies read/write admission and is not retained across boots. */
static struct {
    uint32_t metadata[1024][3];
    uint8_t map_sha256[32],capture_root_sha256[32],current_root_sha256[32],base_sha256[32],lease_sha256[32];
    uint64_t capture_root_generation;
    uint32_t entries,map_bytes,epoch,next_virtual,first_virtual,matches;
    uint16_t first_physical[4];
    bool verified,classified;
} os_map_observation __attribute__((section(".media_workspace"),aligned(32)));
static void os_map_observe_begin(void);
static void os_map_observe_page(unsigned,const uint8_t *);
static void os_map_observe_poll(void);
