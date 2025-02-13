/*
 * This file is partially copied from https://github.com/checkpoint-restore/criu
 * SPDX-License-Identifier: GPL-2.0
 *
 * This file may have been modified by Bytedance Ltd. and/or its affiliates
 * ("Bytedance's Modifications"). All Bytedance's Modifications are Copyright
 * (2023-2025) Bytedance Ltd. and/or its affiliates.
 */
#ifndef ZDTM_GET_SMAPS_BITS_H_
#define ZDTM_GET_SMAPS_BITS_H_

extern int get_smaps_bits(unsigned long where, unsigned long *flags, unsigned long *madv);

#endif /* ZDTM_GET_SMAPS_BITS_H_ */
