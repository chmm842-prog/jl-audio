#ifndef BOARD_CONFIG_H
#define BOARD_CONFIG_H

/*选择芯片型号*/

//7911B
//#define CONFIG_BOARD_7911BB

//7916A
#define CONFIG_BOARD_7916AB


/*选择PCB板配置*/
#define CONFIG_BOARD_DEV_KIT


//7911B
#if defined CONFIG_BOARD_7911BA || defined CONFIG_BOARD_7911BB || defined CONFIG_BOARD_7911B0 || defined CONFIG_BOARD_7911B8 || defined CONFIG_BOARD_7912AB || defined CONFIG_BOARD_7915AA || defined CONFIG_BOARD_7915B6A
#define CONFIG_BOARD_7911B
#endif

//7916A
#if defined CONFIG_BOARD_7916AA || defined CONFIG_BOARD_7916AB
#define CONFIG_BOARD_7916A
#endif

//7911B
#include "board_7911BA_cfg.h"
#include "board_7911BB_cfg.h"
#include "board_7911B0_cfg.h"
#include "board_7911B8_cfg.h"

#include "board_7915AA_cfg.h"
#include "board_7915B6A_cfg.h"

#include "board_7912AB_cfg.h"

//7916A
#include "board_7916AA_cfg.h"
#include "board_7916AB_cfg.h"


#endif
