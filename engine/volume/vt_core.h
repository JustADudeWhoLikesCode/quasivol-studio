// OpenVDB reader, sparse grid encoder for the renderer, and ZIP reading.
#ifndef VT_CORE_H
#define VT_CORE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define VT_ERR_LEN 512

// ---------------------------------------------------------------- VDB files

typedef struct VTFile VTFile;

typedef struct {
  char name[128];
  char type[64];       // e.g. "float", "vec3s"
  char gridClass[32];  // "fog volume", "level set", ...
  char message[160];   // why the grid is unsupported, if it is
  int32_t supported;
  int32_t channels;    // 1 or 3
  int32_t halfFloat;
  int32_t isLevelSet;
  int64_t activeVoxels;  // from metadata, -1 if absent
  int64_t memBytes;      // from metadata, -1 if absent
  int32_t bboxMin[3];    // from metadata
  int32_t bboxMax[3];
  int32_t hasBBox;
  double indexToWorld[16];  // column-major affine matrix
  double bakedRotation[3];  // degrees, XYZ order: a rotation the bake put into the voxels
  int32_t ownFile;          // written by QuasiVol Studio or BulbC++: a fractal, whose density is 0 to 1
  char merged[256];         // names of the in-house effects that were baked into this grid, with spaces between them
  int32_t ownMin[3];        // the box without those effects. Without any it is the same as bbox
  int32_t ownMax[3];
} VTGridInfo;

// `data` must stay valid for as long as the file is open.
VTFile* vt_vdb_open(const uint8_t* data, size_t size, char* err);
void vt_vdb_close(VTFile*);
int32_t vt_vdb_grid_count(const VTFile*);
void vt_vdb_grid_info(const VTFile*, int32_t index, VTGridInfo* out);

enum {
  VT_PRECISION_AUTO = 0,      // lossless if it fits the budget, else compact
  VT_PRECISION_LOSSLESS = 1,  // 16-bit float per voxel (exact for half files)
  VT_PRECISION_COMPACT = 2    // 4/8-bit per voxel, scaled to each 8^3 block
};

// Every entry (top table and node table) is two 32-bit words:
//   x: [31:29] code  [28:0] payload    y: half lo | half hi << 16
// code 0 = constant (value = lo)       code 1/2/3/4 = leaf with 1/4/8/16 bits
// code 7 = child node index in payload
// Leaf payload is the data offset in 64-byte units.
typedef struct {
  void* top;     size_t topBytes;    // topDim.x*y*z entries, z fastest
  void* nodes;   size_t nodeBytes;   // nodeCount * 4096 entries
  void* leaves;  size_t leafBytes;
  int32_t topMin[3];                 // in units of 128 voxels
  int32_t topDim[3];
  int32_t bboxMin[3];                // tight non-background voxel bounds
  int32_t bboxMax[3];                // exclusive
  uint32_t nodeCount;
  uint64_t leafCount;
  uint64_t tileCount;
  uint64_t activeVoxels;
  uint64_t codeCounts[5];
  float minValue, maxValue;
  float background;
  float valueScale;                  // stored value * valueScale = real value
  int32_t usedCompact;
  double maxError;                   // largest quantisation error introduced
} VTGridData;

typedef void (*VTProgress)(void* user, double fraction);

// budgetBytes: leaf memory allowed before AUTO switches to compact.
int32_t vt_grid_load(const VTFile*, int32_t grid, int32_t channel, int32_t precision,
                     size_t budgetBytes, int32_t threads, const volatile int32_t* cancel,
                     VTProgress progress, void* user, VTGridData* out, char* err);
void vt_grid_free(VTGridData*);
// For each of n directions the farthest corner of a filled 8^3 block, in voxels: the outline of what is
// really there, without the empty corners of its box. Writes 3 numbers per direction; 0 if it is all empty.
int32_t vt_grid_outline(const VTGridData*, int32_t n, const double* directions, double* points);
// The value at one voxel; the background where nothing is stored.
float vt_grid_value(const VTGridData*, int32_t x, int32_t y, int32_t z);

// Writes the file again with other leaf values, for packing into projects.
// levels: 0 keeps every value; otherwise values are rounded to that many steps
// between 0 and the grid's largest value. expand: 1 stores the values
// uncompressed, so that compressing the whole file afterwards works better.
typedef int32_t (*VTSink)(void* user, const void* data, size_t size);
int32_t vt_vdb_repack(const VTFile*, int32_t levels, int32_t expand, int32_t threads, const volatile int32_t* cancel,
                      VTProgress progress, void* user, VTSink sink, void* sinkUser, double* maxError, char* err);

// ---------------------------------------------------------------- ZIP files

typedef struct VTZip VTZip;

typedef struct {
  char name[512];
  int32_t method;     // 0 stored, 8 deflate
  int32_t isLink;     // symbolic link (content = target name)
  int32_t isDir;
  uint64_t compressedSize;
  uint64_t size;
} VTZipEntry;

typedef struct {
  const uint8_t* data;
  size_t size;
  void* handle;  // owned memory, released by vt_blob_free; NULL for views
} VTBlob;

VTZip* vt_zip_open(const char* path, char* err);
// Opens a ZIP stored inside another ZIP. Stored entries are read in place.
// Compressed ones are unpacked to an unlinked temporary file in tempDir, which
// the system reclaims even if the process is killed.
VTZip* vt_zip_open_nested(VTZip* parent, int32_t entry, const char* tempDir,
                          const volatile int32_t* cancel, char* err);
void vt_zip_close(VTZip*);
int32_t vt_zip_count(const VTZip*);
void vt_zip_entry(const VTZip*, int32_t index, VTZipEntry* out);
int32_t vt_zip_read(VTZip*, int32_t index, const volatile int32_t* cancel, VTBlob* out, char* err);
// An entry as it is stored, still compressed, so that it can go into another ZIP unchanged.
// The bytes belong to the archive and stay valid while it is open.
typedef struct {
  const uint8_t* data;
  uint64_t compressedSize;
  uint64_t size;
  uint32_t crc;
  int32_t method;  // 0 stored, 8 deflate
} VTZipRaw;
int32_t vt_zip_raw(const VTZip*, int32_t index, VTZipRaw* out, char* err);
int32_t vt_map_file(const char* path, VTBlob* out, char* err);
void vt_blob_free(VTBlob*);

#ifdef __cplusplus
}
#endif
#endif
