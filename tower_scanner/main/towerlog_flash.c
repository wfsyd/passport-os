// The towerlog partition, as a towerlog_io_t. The only esp_partition code for the log. GPL-3.0.
#include "towerlog_flash.h"
#include "esp_partition.h"

static const esp_partition_t *part(void) {
  return esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, "towerlog");
}

static int f_read(void *ctx, uint32_t off, void *buf, uint32_t len) {
  return esp_partition_read((const esp_partition_t *)ctx, off, buf, len) == ESP_OK ? 0 : -1;
}

static int f_write(void *ctx, uint32_t off, const void *buf, uint32_t len) {
  return esp_partition_write((const esp_partition_t *)ctx, off, buf, len) == ESP_OK ? 0 : -1;
}

static int f_erase(void *ctx, uint32_t off) {
  return esp_partition_erase_range((const esp_partition_t *)ctx, off, TOWERLOG_SECTOR) == ESP_OK ? 0 : -1;
}

bool towerlog_flash_open(towerlog_t *l) {
  const esp_partition_t *p = part();
  if (!p || p->size < TOWERLOG_SECTOR * TOWERLOG_SECTORS) return false;
  towerlog_io_t io = {(void *)p, TOWERLOG_SECTOR * TOWERLOG_SECTORS, f_read, f_write, f_erase};
  return towerlog_open(l, io) == 0;
}
