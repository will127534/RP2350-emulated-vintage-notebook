#pragma once
#define TINFL_LZ_DICT_SIZE 32768
typedef int tinfl_decompressor; typedef int tinfl_status;
#define TINFL_STATUS_DONE 0
#define TINFL_FLAG_PARSE_ZLIB_HEADER 1
#define TINFL_FLAG_HAS_MORE_INPUT 2
#define tinfl_init(z) (*(z)=0)
static int tinfl_decompress(int*,const uint8_t*,size_t*,uint8_t*,uint8_t*,size_t*,int) { return -1; }
