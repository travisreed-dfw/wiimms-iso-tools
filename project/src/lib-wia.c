
/***************************************************************************
 *                    __            __ _ ___________                       *
 *                    \ \          / /| |____   ____|                      *
 *                     \ \        / / | |    | |                           *
 *                      \ \  /\  / /  | |    | |                           *
 *                       \ \/  \/ /   | |    | |                           *
 *                        \  /\  /    | |    | |                           *
 *                         \/  \/     |_|    |_|                           *
 *                                                                         *
 *                           Wiimms ISO Tools                              *
 *                         https://wit.wiimm.de/                           *
 *                                                                         *
 ***************************************************************************
 *                                                                         *
 *   This file is part of the WIT project.                                 *
 *   Visit https://wit.wiimm.de/ for project details and sources.          *
 *                                                                         *
 *   Copyright (c) 2009-2021 by Dirk Clemens <wiimm@wiimm.de>              *
 *                                                                         *
 ***************************************************************************
 *                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 2 of the License, or     *
 *   (at your option) any later version.                                   *
 *                                                                         *
 *   This program is distributed in the hope that it will be useful,       *
 *   but WITHOUT ANY WARRANTY; without even the implied warranty of        *
 *   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the         *
 *   GNU General Public License for more details.                          *
 *                                                                         *
 *   See file gpl-2.0.txt or http://www.gnu.org/licenses/gpl-2.0.txt       *
 *                                                                         *
 ***************************************************************************/

#define _GNU_SOURCE 1

#include "dclib/dclib-debug.h"
#include "iso-interface.h"
#include "lib-bzip2.h"
#include "lib-lzma.h"

#ifdef HAVE_ZSTD
  #include "zstd/zstd.h"
#endif

///////////////////////////////////////////////////////////////////////////////


	//////////////////////////////////
	//  [[2do]]:
	//	- WIA_MM_GROWING
	//	- raw data not 4-aligned
	//////////////////////////////////

//
///////////////////////////////////////////////////////////////////////////////
///////////////			    consts			///////////////
///////////////////////////////////////////////////////////////////////////////

#define WATCH_GROUP -1		// -1: disabled
#define WATCH_SUB_GROUP 0

///////////////////////////////////////////////////////////////////////////////

#if 0
    #undef  PRINT
    #define PRINT noPRINT
    #undef  PRINT_IF
    #define PRINT_IF noPRINT
#endif

//
///////////////////////////////////////////////////////////////////////////////
///////////////			    static data			///////////////
///////////////////////////////////////////////////////////////////////////////

static bool empty_decrypted_sector_initialized = false;
static wd_part_sector_t empty_decrypted_sector;


//
///////////////////////////////////////////////////////////////////////////////
///////////////			    manage WIA			///////////////
///////////////////////////////////////////////////////////////////////////////

void ResetWIA
(
    wia_controller_t	* wia		// NULL or valid pointer
)
{
    if (wia)
    {
	wd_close_disc(wia->wdisc);
	FREE(wia->part);
	FREE(wia->raw_data);
	FREE(wia->group);
	FREE(wia->gdata);
	FREE(wia->rvz_packed);
	FREE(wia->rvz_buf);
	FREE(wia->zstd_buf);
     #ifdef HAVE_ZSTD
	ZSTD_freeCCtx(wia->zstd_cctx);
     #endif
	wd_reset_memmap(&wia->memmap);

	memset(wia,0,sizeof(*wia));
    }
}

///////////////////////////////////////////////////////////////////////////////

static u32 AllocBufferWIA
(
    wia_controller_t	* wia,		// valid pointer
    u32			chunk_size,	// wanted chunk size
    bool		is_writing,	// true: cut chunk size
    bool		calc_only	// true: don't allocate memory
)
{
    DASSERT(wia);

    u32 chunk_groups = chunk_size <= 1
		? WIA_DEF_CHUNK_FACTOR
		: ( chunk_size + WIA_BASE_CHUNK_SIZE/2 ) / WIA_BASE_CHUNK_SIZE;
		
    if (!chunk_groups)
	chunk_groups = 1;
    else if ( is_writing && chunk_groups > WIA_MAX_CHUNK_FACTOR )
	chunk_groups = WIA_MAX_CHUNK_FACTOR;

    chunk_size = chunk_groups * WIA_BASE_CHUNK_SIZE;

    wia->chunk_size	= chunk_size;
    wia->chunk_groups	= chunk_groups;
    wia->chunk_sectors	= chunk_groups * WII_GROUP_SECTORS;
    wia->file_chunk_size = chunk_size;	// changed later for small RVZ chunks
    wia->sub_chunks	= 1;

    u32 needed_tempbuf_size
		= wia->chunk_groups
		* ( WII_GROUP_SIZE + WII_N_HASH_GROUP * sizeof(wia_exception_t) );
    wia->memory_usage = needed_tempbuf_size + chunk_size;

    if (calc_only)
    {
	wia->gdata_size = chunk_size;
	FREE(wia->gdata);
	wia->gdata = 0;
    }
    else
    {
	PRINT("CHUNK_SIZE=%s, GDATA_SIZE=%s, IOBUF_SIZE=%s/%s, G+S=%u,%u\n",
	    wd_print_size_1024(0,0,wia->chunk_size,0),
	    wd_print_size_1024(0,0,wia->gdata_size,0),
	    wd_print_size_1024(0,0,needed_tempbuf_size,0),
	    wd_print_size_1024(0,0,tempbuf_size,0),
	    wia->chunk_groups, wia->chunk_sectors );

	AllocTempBuffer(needed_tempbuf_size);
	if ( !wia->gdata || wia->gdata_size != chunk_size )
	{
	    wia->gdata_size = chunk_size;
	    FREE(wia->gdata);
	    wia->gdata = MALLOC(wia->gdata_size);
	}
    }

    DASSERT( calc_only || wia->gdata );
    DASSERT( calc_only || tempbuf );
    DASSERT( wia->chunk_sectors == wia->chunk_groups * WII_GROUP_SECTORS );

    return wia->chunk_size;
};

///////////////////////////////////////////////////////////////////////////////

static void AllocBufferRVZ
(
    // RVZ allows chunks smaller than 2 MiB. 'gdata' is always at least 2 MiB
    // (WIA_BASE_CHUNK_SIZE), because the hashes are calculated for such
    // groups. So a 'gdata' consists of some file chunks.

    wia_controller_t	* wia,		// valid pointer
    u32			chunk_size	// chunk size: power of 2,
					// >= RVZ_MIN_CHUNK_SIZE, < WIA_BASE_CHUNK_SIZE
)
{
    DASSERT(wia);
    DASSERT( chunk_size >= RVZ_MIN_CHUNK_SIZE && chunk_size < WIA_BASE_CHUNK_SIZE );
    DASSERT( !( chunk_size & chunk_size - 1 ) );

    AllocBufferWIA(wia,WIA_BASE_CHUNK_SIZE,false,false);
    wia->file_chunk_size = chunk_size;
    wia->sub_chunks = WIA_BASE_CHUNK_SIZE / chunk_size;
}

///////////////////////////////////////////////////////////////////////////////

u32 CalcMemoryUsageWIA
(
    wd_compression_t	compression,	// compression method
    int			compr_level,	// valid are 1..9 / 0: use default value
    u32			chunk_size,	// wanted chunk size
    bool		is_writing	// false: reading mode, true: writing mode
)
{
    wia_controller_t wia;
    memset(&wia,0,sizeof(wia));
    u32 size = AllocBufferWIA(&wia,chunk_size,is_writing,true);
    ResetWIA(&wia);

    switch(compression)
    {
	case WD_COMPR__N:
	case WD_COMPR_NONE:
	case WD_COMPR_PURGE:
	    break;

	case WD_COMPR_BZIP2:
	 #ifndef NO_BZIP2
	    size += CalcMemoryUsageBZIP2(compr_level,is_writing);
	 #endif
	    break;

	case WD_COMPR_LZMA:
	    size += CalcMemoryUsageLZMA(compr_level,is_writing);
	    break;

	case WD_COMPR_LZMA2:
	    size += CalcMemoryUsageLZMA2(compr_level,is_writing);
	    break;

	case WD_COMPR_ZSTD:
	    size += 2 * wia.chunk_size; // only a rough estimation
	    break;
    }

    return size;
}

///////////////////////////////////////////////////////////////////////////////

int CalcDefaultSettingsWIA
(
    wd_compression_t	* compression,	// NULL or compression method
    int			* compr_level,	// NULL or compression level
    u32			* chunk_size	// NULL or wanted chunk size
)
{
    //----- get param

    wd_compression_t
	compr = compression ? *compression : WD_COMPR__DEFAULT;
    int level = compr_level ? *compr_level : 0;
    u32 csize = chunk_size  ? *chunk_size  : 0;


    //----- normalize compression method

    if ( (unsigned)compr >= WD_COMPR__N )
	compr = WD_COMPR__DEFAULT;


    //----- normalize compression level

    u32 clevel = WIA_DEF_CHUNK_FACTOR;
    switch(compr)
    {
	case WD_COMPR__N:
	case WD_COMPR_NONE:
	case WD_COMPR_PURGE:
	    level = 0;
	    //clevel = WIA_DEF_CHUNK_FACTOR; // == default setting
	    break;

	case WD_COMPR_BZIP2:
	 #ifdef NO_BZIP2
	    level = 0;
	 #else
	    level = CalcCompressionLevelBZIP2(level);
	 #endif
	    //clevel = WIA_DEF_CHUNK_FACTOR; // == default setting
	    break;

	case WD_COMPR_LZMA:
	case WD_COMPR_LZMA2:
	    level = CalcCompressionLevelLZMA(level);
	    //clevel = WIA_DEF_CHUNK_FACTOR; // == default setting
	    break;

	case WD_COMPR_ZSTD:
	    if ( level < 1 || level > 9 )
		level = RVZ_DEF_ZSTD_LEVEL;
	    break;
    }


    //----- normalize compression chunksize

    if ( csize > 1 )
    {
	clevel = csize / WIA_BASE_CHUNK_SIZE;
	if (!clevel)
	    clevel = 1;
	else if ( clevel > WIA_MAX_CHUNK_FACTOR )
	    clevel = WIA_MAX_CHUNK_FACTOR;
    }
    csize = clevel * WIA_BASE_CHUNK_SIZE;


    //----- store results

    int stat = 0;
    if ( compression && *compression != compr )
    {
	*compression = compr;
	stat |= 1;
    }
    if ( compr_level && *compr_level != level )
    {
	*compr_level = level;
	stat |= 2;
    }
    if ( chunk_size && *chunk_size != csize )
    {
	*chunk_size = csize;
	stat |= 4;
    }
    return stat;
}

///////////////////////////////////////////////////////////////////////////////

bool IsWIA
(
    const void		* data,		// data to check
    size_t		data_size,	// size of data
    void		* id6_result,	// not NULL: store ID6 (6 bytes without null term)
    wd_disc_type_t	* disc_type,	// not NULL: store disc type
    wd_compression_t	* compression	// not NULL: store compression
)
{
    bool is_wia = false;
    const wia_file_head_t * fhead = data;
    if ( data_size >= sizeof(wia_file_head_t) )
    {
	if (   !memcmp(fhead->magic,WIA_MAGIC,sizeof(fhead->magic))
	    || !memcmp(fhead->magic,RVZ_MAGIC,sizeof(fhead->magic)) )
	{
	    sha1_hash_t hash;
	    SHA1( (u8*)fhead, sizeof(*fhead)-sizeof(fhead->file_head_hash), hash );
	    is_wia = !memcmp(hash,fhead->file_head_hash,sizeof(hash));
	    //HEXDUMP(0,0,0,-WII_HASH_SIZE,hash,WII_HASH_SIZE);
	    //HEXDUMP(0,0,0,-WII_HASH_SIZE,fhead->file_head_hash,WII_HASH_SIZE);
	}
    }

    const wia_disc_t * disc = (const wia_disc_t*)(fhead+1);

    if (id6_result)
    {
	memset(id6_result,0,6);
	if ( is_wia && data_size >= (ccp)&disc->dhead - (ccp)data + 6 )
	    memcpy(id6_result,&disc->dhead,6);
    }

    if (disc_type)
    {
	*disc_type = is_wia && data_size >= (ccp)&disc->disc_type
						- (ccp)data + sizeof(disc->disc_type)
		? ntohl(disc->disc_type)
		: 0;
    }

    if (compression)
    {
	*compression = is_wia && data_size >= (ccp)&disc->compression
						- (ccp)data + sizeof(disc->compression)
		? ntohl(disc->compression)
		: 0;
    }

    return is_wia;
}

//
///////////////////////////////////////////////////////////////////////////////
///////////////			read helpers			///////////////
///////////////////////////////////////////////////////////////////////////////

static u32 calc_except_size
(
    const void		* except,	// pointer to wia_except_list_t
    u32			n_groups	// number of groups
)
{
    DASSERT(except);
    DASSERT( be16(except) == ntohs(((wia_except_list_t*)except)->n_exceptions) );

    wia_except_list_t * elist = (wia_except_list_t*)except;
    while ( n_groups-- > 0 )
	elist = (wia_except_list_t*)( elist->exception + ntohs(elist->n_exceptions) );

    return (ccp)elist - (ccp)except;
}

///////////////////////////////////////////////////////////////////////////////

static u64 calc_group_size
(
    wia_controller_t	* wia,		// valid pointer
    u32			first_group,	// index of first group
    u32			n_groups	// number of groups
)
{
    DASSERT(wia);
    DASSERT( first_group <= wia->disc.n_groups );
    DASSERT( first_group + n_groups <= wia->disc.n_groups );

    u64 size = 0;
    wia_group_t * grp = wia->group + first_group;
    while ( n_groups-- > 0 )
    {
	size += ntohl(grp->data_size) & ~RVZ_COMPRESSED_FLAG; // WIA: never set
	grp++;
    }

    return size;
}

///////////////////////////////////////////////////////////////////////////////

static enumError expand_segments
(
    SuperFile_t		* sf,		// source file
    const wia_segment_t	* seg,		// source segment pointer
    void		* seg_end,	// end of segment space
    void		* dest_ptr,	// pointer to destination
    u32			dest_size	// size of destination
)
{
    DASSERT( seg );
    DASSERT( seg_end );
    DASSERT( dest_ptr );
    DASSERT( dest_size >= 8 );
    DASSERT( !(dest_size&3) );

    u8 * dest = dest_ptr;
    memset(dest,0,dest_size);

    while ( seg != seg_end )
    {
	const u32 offset = ntohl(seg->offset);
	const u32 size   = ntohl(seg->size);
	if (!size)
	    break;

	noPRINT("SEG: %p: %x+%x\n",seg,offset,size);

	if ( (u8*)seg >= (u8*)seg_end || offset + size > dest_size )
	{
	    PRINT("seg=%p..%p, off=%x, size=%x, end=%x/%x\n",
		seg, seg_end, offset, size, offset + size, dest_size );
	    return ERROR0(ERR_WIA_INVALID,
		"Invalid WIA data segment: %s\n",sf->f.fname);
	}

	memcpy( dest + offset, seg->data, size );
	seg = (wia_segment_t*)( seg->data + size );
    }
    
    return ERR_OK;
}

///////////////////////////////////////////////////////////////////////////////

static u8 * need_buf
(
    u8			** buf,		// pointer to the buffer pointer
    u32			* buf_size,	// pointer to the alloced size
    u32			needed		// needed size
)
{
    DASSERT(buf);
    DASSERT(buf_size);
    if ( !*buf || *buf_size < needed )
    {
	FREE(*buf);
	*buf = MALLOC(needed);
	*buf_size = needed;
    }
    return *buf;
}

///////////////////////////////////////////////////////////////////////////////

static enumError decompress_data
(
    SuperFile_t		* sf,		// source file
    wd_compression_t	compression,	// compression method, not PURGE
    u64			file_offset,	// file offset
    u32			file_data_size,	// file data size
    void		* dest,		// valid pointer to destination
    u32			dest_size,	// size of destination
    u32			* dest_written	// store number of bytes written to 'dest'
)
{
    DASSERT(sf);
    DASSERT(sf->wia);
    DASSERT(dest);
    DASSERT(dest_written);

    wia_controller_t * wia = sf->wia;
    *dest_written = 0;

    switch (compression)
    {
      //----------------------------------------------------------------------

      case WD_COMPR_NONE:
      {
	if ( file_data_size > dest_size )
	    return ERROR0(ERR_WIA_INVALID,
		"WIA chunk size too large: %s\n",sf->f.fname);

	enumError err = ReadAtF( &sf->f, file_offset, dest, file_data_size );
	if (err)
	    return err;
	*dest_written = file_data_size;
      }
      break;

      //----------------------------------------------------------------------

      case WD_COMPR_BZIP2:

 #ifdef NO_BZIP2
	return ERROR0(ERR_NOT_IMPLEMENTED,
			"No WIA/BZIP2 support for this release! Sorry!\n");
 #else
      {
	ASSERT(sf->f.fp);
	enumError err = SeekF(&sf->f,file_offset);
	if (err)
	    return err;

	BZIP2_t bz;
	err = DecBZIP2_Open(&bz,&sf->f);
	if (err)
	    return err;

	// bzip2 reads direct from the stream, so the file position is unknown
	// now. Without this, a second read at the same offset doesn't seek.
	// RVZ does that if groups share their data.
	sf->f.file_off = (off_t)-1;

	err = DecBZIP2_Read(&bz,dest,dest_size,dest_written);
	if (err)
	    return err;

	err = DecBZIP2_Close(&bz);
	if (err)
	    return err;
      }
      break;

 #endif // !NO_BZIP2

      //----------------------------------------------------------------------

      case WD_COMPR_LZMA:
      case WD_COMPR_LZMA2:
      {
	noPRINT("SEEK TO %llx=%llu\n",file_offset,file_offset);
	enumError err = SeekF(&sf->f,file_offset);
	if (err)
	    return err;

	err = compression == WD_COMPR_LZMA
		? DecLZMA_File2Buf( sf, file_data_size, dest, dest_size,
					dest_written, wia->disc.compr_data )
		: DecLZMA2_File2Buf( sf, file_data_size, dest, dest_size,
					dest_written, wia->disc.compr_data );
	if (err)
	    return err;
      }
      break;

      //----------------------------------------------------------------------

      case WD_COMPR_ZSTD:

 #ifndef HAVE_ZSTD
	return ERROR0(ERR_NOT_IMPLEMENTED,
		"This RVZ uses the compression method ZSTD, but this build"
		" has no `zstd´ support: %s\n",sf->f.fname);
 #else
      {
	u8 * src = need_buf(&wia->zstd_buf,&wia->zstd_buf_size,file_data_size);
	enumError err = ReadAtF( &sf->f, file_offset, src, file_data_size );
	if (err)
	    return err;

	const size_t stat = ZSTD_decompress(dest,dest_size,src,file_data_size);
	if (ZSTD_isError(stat))
	    return ERROR0(ERR_WIA_INVALID,
		"Error while decompressing ZSTD data (%s): %s\n",
		ZSTD_getErrorName(stat), sf->f.fname );
	*dest_written = stat;
      }
      break;

 #endif // HAVE_ZSTD

      //----------------------------------------------------------------------

      case WD_COMPR_PURGE:
      case WD_COMPR__N:
	return ERROR0(ERR_INTERNAL,0);
    }

    return ERR_OK;
}

///////////////////////////////////////////////////////////////////////////////

static enumError read_data
(
    SuperFile_t		* sf,		// source file
    u64			file_offset,	// file offset
    u32			file_data_size,	// expected file data size
    bool		have_except,	// true: data contains exception list and
					// the exception list is stored in 'tempbuf'
    void		* inbuf,	// valid pointer to data
    u32			inbuf_size	// size of data to read
)
{   
    DASSERT( sf );
    DASSERT( sf->wia );
    DASSERT( inbuf );
    DASSERT( inbuf_size );

    wia_controller_t * wia = sf->wia;
    DASSERT(wia);

    if ( file_data_size > 2 * tempbuf_size )
	return ERROR0(ERR_WIA_INVALID,
	    "WIA chunk size too large: %s\n",sf->f.fname);

    bool align_except = false;
    u32 data_bytes_read = 0;

    u8  * dest    = have_except ? tempbuf : inbuf;
    u32 dest_size = have_except ? tempbuf_size : inbuf_size;

    switch ((wd_compression_t)wia->disc.compression)
    {
      //----------------------------------------------------------------------

      case WD_COMPR_NONE:
      {
	noPRINT(">> READ NONE: %9llx, %6x => %6x, except=%d, dest=%p, iobuf=%p\n",
		file_offset, file_data_size, inbuf_size, have_except, dest, tempbuf );

	if ( file_data_size > dest_size )
	    return ERROR0(ERR_WIA_INVALID,
		"WIA chunk size too large: %s\n",sf->f.fname);

	enumError err = ReadAtF( &sf->f, file_offset, dest, file_data_size );
	if (err)
	    return err;
	data_bytes_read = file_data_size;
	align_except = true;
      }
      break;

      //----------------------------------------------------------------------

      case WD_COMPR_PURGE:
      {
	enumError err = ReadAtF( &sf->f, file_offset, tempbuf, file_data_size );
	if (err)
	    return err;

	if ( file_data_size <= WII_HASH_SIZE )
	    return ERROR0(ERR_WIA_INVALID,
		"Invalid WIA data size: %s\n",sf->f.fname);
		
	file_data_size -= WII_HASH_SIZE;
	sha1_hash_t hash;
	SHA1(tempbuf,file_data_size,hash);
	if (memcmp(hash,tempbuf+file_data_size,WII_HASH_SIZE))
	{
	    HEXDUMP16(0,0,inbuf,16);
	    HEXDUMP(0,0,0,-WII_HASH_SIZE,tempbuf+file_data_size,WII_HASH_SIZE);
	    HEXDUMP(0,0,0,-WII_HASH_SIZE,hash,WII_HASH_SIZE);
	    return ERROR0(ERR_WIA_INVALID,
		"SHA1 check for WIA data segment failed: %s\n",sf->f.fname);
	}
    
	const u32 except_size
	    = have_except ? calc_except_size(tempbuf,wia->chunk_groups) + 3 & ~(u32)3 : 0;
	wia_segment_t * seg = (wia_segment_t*)( tempbuf + except_size );
	err = expand_segments( sf, seg, tempbuf+file_data_size,
				inbuf, inbuf_size );
	if (err)
	    return err;
	data_bytes_read = inbuf_size; // extraction is ok
	have_except = false; // no more exception handling needed
      }
      break;

      //----------------------------------------------------------------------

      case WD_COMPR_BZIP2:
      case WD_COMPR_LZMA:
      case WD_COMPR_LZMA2:
      case WD_COMPR_ZSTD:
      {
	enumError err = decompress_data( sf, wia->disc.compression, file_offset,
				file_data_size, dest, dest_size, &data_bytes_read );
	if (err)
	    return err;
      }
      break;

      //----------------------------------------------------------------------

      // no default case defined
      //	=> compiler checks the existence of all enum values

      case WD_COMPR__N:
	ASSERT(0);
    }
    
    if (have_except)
    {
	u32 except_size = calc_except_size(dest,wia->chunk_groups);
	if (align_except)
	    except_size = except_size + 3 & ~(u32)3;
	noPRINT("%u exceptions, size=%u\n",be16(dest),except_size);

	data_bytes_read -= except_size;
	DASSERT( dest != inbuf );
	DASSERT( dest == tempbuf );
	memcpy( inbuf, dest + except_size, inbuf_size );
	//HEXDUMP16(0,1,inbuf,16);
    }

    if ( data_bytes_read != inbuf_size )
	    return ERROR0(ERR_WIA_INVALID,
		"WIA chunk size miss match [%x,%x]: %s\n",
			data_bytes_read, inbuf_size, sf->f.fname );

    return ERR_OK;
}

///////////////////////////////////////////////////////////////////////////////
///////////////			RVZ read helpers		///////////////
///////////////////////////////////////////////////////////////////////////////
// The junk data of GameCube and Wii discs is created by a lagged Fibonacci
// generator (f=xor, j=32, k=521). RVZ stores only the seed of such data.
// 'buf' holds the generator state in the byte order of the output.

enum
{
    RVZ_LFG_K		= 521,
    RVZ_LFG_J		= 32,
    RVZ_LFG_SEED_WORDS	= RVZ_SEED_SIZE / 4,
    RVZ_LFG_BYTES	= RVZ_LFG_K * 4,
};

typedef struct rvz_lfg_t
{
    u32			buf[RVZ_LFG_K];	// state, ready for output
    u32			pos;		// byte position in 'buf'
}
rvz_lfg_t;

//-----------------------------------------------------------------------------

static void rvz_lfg_forward ( rvz_lfg_t * lfg )
{
    DASSERT(lfg);

    int i;
    for ( i = 0; i < RVZ_LFG_J; i++ )
	lfg->buf[i] ^= lfg->buf[ i + RVZ_LFG_K - RVZ_LFG_J ];
    for ( ; i < RVZ_LFG_K; i++ )
	lfg->buf[i] ^= lfg->buf[ i - RVZ_LFG_J ];
}

//-----------------------------------------------------------------------------

static void rvz_lfg_setup
(
    rvz_lfg_t		* lfg,		// generator to setup
    const u8		* seed,		// RVZ_SEED_SIZE bytes, big endian words
    u32			skip		// number of output bytes to skip
)
{
    DASSERT(lfg);
    DASSERT(seed);

    int i;
    u32 * buf = lfg->buf;
    for ( i = 0; i < RVZ_LFG_SEED_WORDS; i++ )
	buf[i] = be32( seed + 4*i );
    for ( ; i < RVZ_LFG_K; i++ )
	buf[i] = buf[i-17] << 23 ^ buf[i-16] >> 9 ^ buf[i-1];

    // The output bytes of a word are: bits 31..24, 25..18 (!), 15..8, 7..0.
    // Xor doesn't care about that, so convert the words only once.
    for ( i = 0; i < RVZ_LFG_K; i++ )
	buf[i] = htonl( ( buf[i] & 0xff00ffff ) | ( buf[i] >> 2 & 0x00ff0000 ) );

    for ( i = 0; i < 4; i++ )
	rvz_lfg_forward(lfg);

    for ( ; skip >= RVZ_LFG_BYTES; skip -= RVZ_LFG_BYTES )
	rvz_lfg_forward(lfg);
    lfg->pos = skip;
}

//-----------------------------------------------------------------------------

static void rvz_lfg_read
(
    rvz_lfg_t		* lfg,		// valid generator
    u8			* dest,		// destination buffer
    u32			size		// number of bytes to create
)
{
    DASSERT(lfg);
    DASSERT(dest);

    while ( size > 0 )
    {
	u32 n = RVZ_LFG_BYTES - lfg->pos;
	if ( n > size )
	     n = size;
	memcpy( dest, (u8*)lfg->buf + lfg->pos, n );
	dest += n;
	size -= n;
	lfg->pos += n;
	if ( lfg->pos == RVZ_LFG_BYTES )
	{
	    rvz_lfg_forward(lfg);
	    lfg->pos = 0;
	}
    }
}

///////////////////////////////////////////////////////////////////////////////

void CreateJunkRVZ
(
    const u8		* seed,		// RVZ_SEED_SIZE bytes
    u64			data_offset,	// offset of the data, relative to the start
					// of the raw data or partition data
    void		* dest,		// destination buffer
    u32			size		// number of bytes to create
)
{
    // The generator restarts at each sector, hashes not counted.

    rvz_lfg_t lfg;
    rvz_lfg_setup( &lfg, seed, data_offset % WII_SECTOR_SIZE );
    rvz_lfg_read(&lfg,dest,size);
}

///////////////////////////////////////////////////////////////////////////////

static enumError rvz_unpack
(
    SuperFile_t		* sf,		// source file, for error messages
    const u8		* src,		// RVZ packed data
    u32			src_size,	// size of 'src'
    u8			* dest,		// destination buffer
    u32			dest_size,	// expected size of unpacked data
    u64			data_offset	// offset of the data, relative to the start
					// of the raw data or partition data
)
{
    DASSERT(sf);
    DASSERT(src);
    DASSERT(dest);

    const u8 * src_end  = src + src_size;
    u8 * dest_end = dest + dest_size;

    while ( src < src_end )
    {
	if ( src_end - src < 4 )
	    goto invalid;
	u32 size = be32(src);
	src += 4;

	if ( size & RVZ_JUNK_FLAG )
	{
	    size &= ~RVZ_JUNK_FLAG;
	    if ( src_end - src < RVZ_SEED_SIZE || size > dest_end - dest )
		goto invalid;

	    CreateJunkRVZ(src,data_offset,dest,size);
	    src += RVZ_SEED_SIZE;
	}
	else
	{
	    if ( size > src_end - src || size > dest_end - dest )
		goto invalid;
	    memcpy(dest,src,size);
	    src += size;
	}
	dest += size;
	data_offset += size;
    }

    if ( dest == dest_end )
	return ERR_OK;

 invalid:
    return ERROR0(ERR_WIA_INVALID,"Invalid RVZ packed data: %s\n",sf->f.fname);
}

///////////////////////////////////////////////////////////////////////////////

static enumError read_rvz_chunk
(
    SuperFile_t		* sf,		// source file
    u32			group,		// index of the group
    u8			* dest,		// destination buffer
    u32			dest_size,	// size of the chunk data
    u32			n_except_lists,	// number of exception lists of the chunk
    const u8		** except,	// store a pointer to the exception lists,
					// or NULL if all lists are empty
    u32			* except_size,	// store size of exception lists
    u64			data_offset	// offset of the data, relative to the start
					// of the raw data or partition data
)
{
    DASSERT(sf);
    DASSERT(sf->wia);
    DASSERT(dest);
    DASSERT(except);
    DASSERT(except_size);

    wia_controller_t * wia = sf->wia;
    DASSERT( group < wia->group_used );
    DASSERT( wia->rvz_packed );

    *except = 0;
    *except_size = 0;

    const wia_group_t * grp = wia->group + group;
    u32 file_size = ntohl(grp->data_size);
    const wd_compression_t compr = file_size & RVZ_COMPRESSED_FLAG
				 ? wia->disc.compression : WD_COMPR_NONE;
    file_size &= ~RVZ_COMPRESSED_FLAG;
    if (!file_size)
    {
	memset(dest,0,dest_size);
	return ERR_OK;
    }

    const u32 packed_size = wia->rvz_packed[group];
    const u32 payload_size = packed_size ? packed_size : dest_size;

    u64 buf_size = n_except_lists
		 * ( sizeof(wia_except_list_t)
			+ RVZ_MAX_EXCEPT_PER_LIST * sizeof(wia_exception_t) )
		 + 4 + (u64)payload_size;
    if ( compr == WD_COMPR_NONE && buf_size < file_size )
	buf_size = file_size;
    if ( buf_size > 0x7fffffff )
	return ERROR0(ERR_WIA_INVALID,"RVZ chunk too large: %s\n",sf->f.fname);

    u8 * buf = need_buf(&wia->rvz_buf,&wia->rvz_buf_size,buf_size);
    u32 buf_used;
    enumError err = decompress_data( sf, compr, (u64)ntohl(grp->data_off4) << 2,
					file_size, buf, buf_size, &buf_used );
    if (err)
	return err;


    //--- exception lists

    u32 pos = 0;
    while ( n_except_lists-- > 0 )
    {
	if ( pos + sizeof(wia_except_list_t) > buf_used )
	    goto invalid;
	pos += sizeof(wia_except_list_t) + be16(buf+pos) * sizeof(wia_exception_t);
	if ( pos > buf_used )
	    goto invalid;
    }

    if (pos)
    {
	*except = buf;
	*except_size = pos;
	if ( compr == WD_COMPR_NONE )
	    pos = pos + 3 & ~(u32)3; // u32 alignment
    }


    //--- data

    if ( pos > buf_used || buf_used - pos != payload_size )
	goto invalid;

    if (packed_size)
	return rvz_unpack(sf,buf+pos,packed_size,dest,dest_size,data_offset);

    memcpy(dest,buf+pos,dest_size);
    return ERR_OK;

 invalid:
    return ERROR0(ERR_WIA_INVALID,
		"RVZ chunk size miss match [group %u]: %s\n", group, sf->f.fname );
}

///////////////////////////////////////////////////////////////////////////////

static enumError read_rvz_gdata
(
    SuperFile_t		* sf,		// source file
    u32			group,		// index of the first group to read
    u32			size,		// size of all data to read
    bool		have_except,	// true: data contains exception lists,
					// they are stored in tempbuf
    u32			first_group,	// first group of the raw or partition data
    u32			n_groups	// number of groups of that data
)
{
    DASSERT(sf);
    DASSERT(sf->wia);
    wia_controller_t * wia = sf->wia;
    DASSERT( size <= wia->gdata_size );

    // A chunk of partition data has one exception list for each 2 MiB, but
    // at least 1. Small chunks are joined to the 2 MiB of 'gdata', and so
    // their lists are joined to a single list.

    const u32 chunk_sectors = wia->file_chunk_size / WII_SECTOR_SIZE;
    const u32 chunk_data_size = have_except
			? chunk_sectors * WII_SECTOR_DATA_SIZE
			: wia->file_chunk_size;
    const u32 n_except_lists = !have_except ? 0
			: wia->sub_chunks > 1 ? 1 : wia->chunk_groups;
    const bool join_except = have_except && wia->sub_chunks > 1;

    u8 * except_dest = tempbuf;
    u8 * except_end  = tempbuf + tempbuf_size
		     - WII_GROUP_HASH_SIZE * wia->chunk_groups;
    u32 n_joined = 0;
    if (join_except)
	except_dest += sizeof(wia_except_list_t);

    memset(wia->gdata+size,0,wia->gdata_size-size);

    u32 done = 0, sub;
    for ( sub = 0; done < size; sub++, group++ )
    {
	if ( group < first_group || group - first_group >= n_groups
		|| group >= wia->group_used )
	{
	    return ERROR0(ERR_WIA_INVALID,
			"Access to invalid group: %s\n",sf->f.fname);
	}

	u32 chunk_size = size - done;
	if ( chunk_size > chunk_data_size )
	     chunk_size = chunk_data_size;

	const u8 * except;
	u32 except_size;
	enumError err = read_rvz_chunk( sf, group, wia->gdata + done, chunk_size,
			n_except_lists, &except, &except_size,
			(u64)( group - first_group ) * chunk_data_size );
	if (err)
	    return err;
	done += chunk_size;

	if (!have_except)
	    continue;

	if (!except)
	{
	    if (!join_except)
	    {
		// all lists are empty
		const u32 fill = n_except_lists * sizeof(wia_except_list_t);
		memset(except_dest,0,fill);
		except_dest += fill;
	    }
	    continue;
	}

	if (join_except)
	{
	    except      += sizeof(wia_except_list_t);
	    except_size -= sizeof(wia_except_list_t);
	}
	if ( except_size > except_end - except_dest )
	    return ERROR0(ERR_WIA_INVALID,
			"Too many hash exceptions: %s\n",sf->f.fname);
	memcpy(except_dest,except,except_size);

	if (join_except)
	{
	    // the offsets are relative to the chunk => make them relative to 2 MiB
	    const u32 add = sub * chunk_sectors * WII_SECTOR_HASH_SIZE;
	    wia_exception_t * ex  = (wia_exception_t*)except_dest;
	    wia_exception_t * end = (wia_exception_t*)( except_dest + except_size );
	    for ( ; ex < end; ex++, n_joined++ )
		ex->offset = htons( ntohs(ex->offset) + add );
	}
	except_dest += except_size;
    }

    if (join_except)
    {
	if ( n_joined > 0xffff )
	    return ERROR0(ERR_WIA_INVALID,
			"Too many hash exceptions: %s\n",sf->f.fname);
	((wia_except_list_t*)tempbuf)->n_exceptions = htons(n_joined);
    }

    return ERR_OK;
}

//
///////////////////////////////////////////////////////////////////////////////
///////////////			read group data			///////////////
///////////////////////////////////////////////////////////////////////////////

static enumError read_gdata
(
    SuperFile_t		* sf,		// source file
    u32			group,		// group index
    u32			size,		// group size
    bool		have_except,	// true: data contains exception list and
					// the exception list is stored in tempbuf
    u32			first_group,	// first group of the raw or partition data
    u32			n_groups	// number of groups of that data
)
{
    DASSERT(sf);
    DASSERT(sf->wia);
    wia_controller_t * wia = sf->wia;

    if ( group >= wia->group_used || size > wia->gdata_size )
	return ERROR0(ERR_WIA_INVALID,
			"Access to invalid group: %s\n",sf->f.fname);


    wia->gdata_group = group;
    if (wia->is_rvz)
	return read_rvz_gdata(sf,group,size,have_except,first_group,n_groups);

    wia_group_t * grp = wia->group + group;
    u32 gsize = ntohl(grp->data_size);
    if (gsize)
    {
	memset(wia->gdata+size,0,wia->gdata_size-size);
	return read_data( sf, (u64)ntohl(grp->data_off4)<<2,
			gsize, have_except, wia->gdata, size );
    }
    
    memset(wia->gdata,0,wia->gdata_size);
    if (have_except)
	memset(tempbuf,0,sizeof(wia_except_list_t));
    return ERR_OK;
}

///////////////////////////////////////////////////////////////////////////////

static enumError read_part_gdata
(
    SuperFile_t		* sf,		// source file
    u32			part_index,	// partition index
    u32			group,		// group index
    u32			size,		// group size
    const wia_part_data_t * pd		// partition data of the group
)
{
    DASSERT(sf);
    DASSERT(sf->wia);
    DASSERT(pd);

    noPRINT("SIZE = %x -> %x\n", size, size / WII_SECTOR_SIZE * WII_SECTOR_DATA_SIZE );
    enumError err = read_gdata( sf, group,
				size / WII_SECTOR_SIZE * WII_SECTOR_DATA_SIZE, true,
				pd->group_index, pd->n_groups );
    if (err)
	return err;
    
    wia_controller_t * wia = sf->wia;
    DASSERT( part_index < wia->disc.n_part );
    if ( wia->gdata_part != part_index )
    {
	wia->gdata_part = part_index;
	wd_aes_set_key(&wia->akey,wia->part[part_index].part_key);
    }


    //----- process hash and exceptions

    u8 * hashtab0 = tempbuf + tempbuf_size - WII_GROUP_HASH_SIZE * wia->chunk_groups;
    u8 * hashtab = hashtab0;

    int g;
    wia_except_list_t * except_list = (wia_except_list_t*)tempbuf;
    u8 * gdata = wia->gdata;
    for ( g = 0;
	  g < wia->chunk_groups;
	  g++, gdata += WII_GROUP_DATA_SIZE, hashtab += WII_GROUP_HASH_SIZE )
    {
	DASSERT( hashtab + WII_GROUP_HASH_SIZE <= tempbuf + tempbuf_size );
	memset(hashtab,0,WII_GROUP_HASH_SIZE);
	wd_calc_group_hashes(gdata,hashtab,0,0);

	u32 n_except = ntohs(except_list->n_exceptions);
	wia_exception_t * except = except_list->exception;
	if (n_except)
	{
	 #if WATCH_GROUP >= 0 && defined(TEST)
	    if ( wia->gdata_group == WATCH_GROUP && g == WATCH_SUB_GROUP )
	    {
		FILE * f = fopen("pool/read.except.dump","wb");
		if (f)
		{
		    const size_t sz = sizeof(wia_exception_t);
		    HexDump(f,0,0,9,sz,except_list,sizeof(except_list));
		    HexDump(f,0,0,9,sz,except_list->exception,n_except*sz);
		    fclose(f);
		}
	    }
	 #endif

	    noPRINT("%u exceptions for group %u\n",n_except,group);
	    for ( ; n_except > 0; n_except--, except++  )
	    {
		noPRINT_IF(wia->gdata_group == WATCH_GROUP && g == WATCH_SUB_GROUP,
			    "EXCEPT: %4x: %02x %02x %02x %02x\n",
			    ntohs(except->offset), except->hash[0],
			    except->hash[1], except->hash[2], except->hash[3] );
		if ( ntohs(except->offset) + WII_HASH_SIZE > WII_GROUP_HASH_SIZE )
			return ERROR0(ERR_WIA_INVALID,
				"Invalid hash exception: %s\n",sf->f.fname);
		memcpy( hashtab + ntohs(except->offset), except->hash, WII_HASH_SIZE );
	    }
	}
	except_list = (wia_except_list_t*)except;
	DASSERT( (u8*)except_list < hashtab0 );
    }
    DASSERT( hashtab == tempbuf + tempbuf_size );

 #if WATCH_GROUP >= 0 && defined(TEST)
    if ( wia->gdata_group == WATCH_GROUP )
    {
	PRINT("##### WATCH GROUP #%u #####\n",WATCH_GROUP);
	FILE * f = fopen("pool/read.calc.dump","wb");
	if (f)
	{
	    HexDump(f,0,0,9,16,hashtab,WII_GROUP_HASH_SIZE*wia->chunk_groups);
	    fclose(f);
	}
    }
 #endif


    //----- encrpyt and join data

 #if WATCH_GROUP >= 0 && defined(TEST)
    if ( wia->gdata_group == WATCH_GROUP )
    {
	FILE * f = fopen("pool/read.split.dump","wb");
	if (f)
	{
	    HexDump(f,0,0,9,16,wia->gdata,WII_GROUP_DATA_SIZE*wia->chunk_groups);
	    fclose(f);
	}

	f = fopen("pool/read.hash.dump","wb");
	if (f)
	{
	    HexDump(f,0,0,9,16,hashtab0,WII_GROUP_HASH_SIZE*wia->chunk_groups);
	    fclose(f);
	}
    }
 #endif

    if ( wia->encrypt )
	wd_encrypt_sectors(0,&wia->akey,wia->gdata,
				hashtab0,wia->gdata,wia->chunk_sectors);
    else
	wd_join_sectors(wia->gdata,hashtab0,wia->gdata,wia->chunk_sectors);


 #if WATCH_GROUP >= 0 && defined(TEST)
    if ( wia->gdata_group == WATCH_GROUP )
    {
	FILE * f = fopen("pool/read.all.dump","wb");
	if (f)
	{
	    HexDump(f,0,0,9,16,wia->gdata,wia->chunk_size);
	    fclose(f);
	}
    }
 #endif

    return ERR_OK;
}

//
///////////////////////////////////////////////////////////////////////////////
///////////////			    ReadWIA()			///////////////
///////////////////////////////////////////////////////////////////////////////

enumError ReadWIA 
(
    struct SuperFile_t	* sf,		// source file
    off_t		off,		// file offset
    void		* p_buf,	// destination buffer
    size_t		count		// number of bytes to read
)
{
    ASSERT(sf);
    ASSERT(sf->wia);

    TRACE("#W# -----\n");
    TRACE(TRACE_RDWR_FORMAT, "#W# ReadWIA()",
		GetFD(&sf->f), GetFP(&sf->f),
		(u64)off, (u64)off+count, count, "" );

    char * buf = p_buf;
    memset(buf,0,count);

    if (SIGINT_level>1)
	return ERR_INTERRUPT;

    wia_controller_t * wia = sf->wia;
    if (!wia->is_valid)
	return ERR_WIA_INVALID;

    const u64 off2 = off + count;
    const wd_memmap_item_t * item = wia->memmap.item;
    const wd_memmap_item_t * item_end = item + wia->memmap.used;

    for ( ; item < item_end && item->offset < off2; item++ )
    {
      const u64 end = item->offset + item->size;
      noTRACE("> off=%llx..%llx, item=%llx..%llx\n", (u64)off, off2, item->offset, end );
      if ( item->offset < off2 && end > off )
      {
	u64 overlap1 = item->offset > off ? item->offset : off;
	const u64 overlap2 = end < off2 ? end : off2;
	noTRACE(" -> %llx .. %llx\n",overlap1,overlap2);

	switch (item->mode)
	{
	 case WIA_MM_HEADER_DATA:
	    DASSERT(item->data);
	    noPRINT("> COPY DATA: %9llx .. %9llx\n",overlap1,overlap2);
	    memcpy( buf + (overlap1-off),
		    (u8*)item->data + (overlap1-item->offset),
		    overlap2 - overlap1 );
	    break;


	 case WIA_MM_RAW_GDATA:
	    {
		DASSERT( item->index >= 0 && item->index < wia->raw_data_used );
		wia_raw_data_t * rdata = wia->raw_data + item->index;
		while ( overlap1 < overlap2 )
		{
		    // align content on WII_SECTOR_SIZE!

		    const int base_sector = item->offset / WII_SECTOR_SIZE;
		    const int sector      = overlap1 / WII_SECTOR_SIZE - base_sector;
		    const int base_group  = sector / wia->chunk_sectors;
		    const int group       = base_group * wia->sub_chunks
					  + ntohl(rdata->group_index);

		    u64 base_off = base_sector * (u64)WII_SECTOR_SIZE
				 + base_group  * (u64)wia->chunk_size;
		    u64 end_off  = base_off + wia->chunk_size;
		    if ( end_off > end )
			 end_off = end;

		    noPRINT("\tWIA_MM_RAW_GDATA: s=%d,%d, g=%d,%d/%d, off=%llx..%llx/%llx\n",
			    base_sector, sector,
			    base_group, group, wia->group_used,
			    base_off, end_off, end );
		    DASSERT( base_group * wia->sub_chunks < ntohl(rdata->n_groups) );
		    DASSERT( group >= 0 && group < wia->group_used );

		    if ( group != wia->gdata_group )
		    {
			noPRINT("----- SETUP RAW%4u GROUP %4u/%4u>%4u, off=%9llx, size=%6llx\n",
				item->index, base_group, ntohl(rdata->n_groups), group,
				base_off, end_off - base_off );
			enumError err = read_gdata( sf, group, end_off - base_off, false,
				ntohl(rdata->group_index), ntohl(rdata->n_groups) );
			DASSERT( group == wia->gdata_group );
			if (err)
			    return err;
		    }

		    if ( end_off > overlap2 )
			 end_off = overlap2;

		    noPRINT("> READ RAW DATA:"
			    " %llx .. %llx -> %llx + %llx, base = %9llx + %6x\n",
				overlap1, end_off,
				overlap1 - base_off, end_off - overlap1,
				base_off, wia->gdata_used );
		    memcpy( buf + (overlap1-off),
			    wia->gdata + ( overlap1 - base_off ),
			    end_off - overlap1 );
		    overlap1 = end_off;
		}
	    }
	    break;


	 case WIA_MM_PART_GDATA_0:
	 case WIA_MM_PART_GDATA_1:
	    {
		DASSERT( item->index >= 0 && item->index < wia->disc.n_part );
		wia_part_t * part = wia->part + item->index;
		wia_part_data_t * pd = part->pd + ( item->mode - WIA_MM_PART_GDATA_0 );

		while ( overlap1 < overlap2 )
		{
		    int group = ( overlap1 - item->offset ) / wia->chunk_size;
		    DASSERT( group < pd->n_groups );
		    u64 base_off = item->offset + group * (u64)wia->chunk_size;
		    u64 end_off  = base_off + wia->chunk_size;
		    if ( end_off > end )
			 end_off = end;

		    group = group * wia->sub_chunks + pd->group_index;
		    DASSERT( group >= 0 && group < wia->group_used );

		    if ( group != wia->gdata_group || item->index != wia->gdata_part )
		    {
			noPRINT("----- SETUP PART%3u GROUP %4u/%4u>%4u, off=%9llx, size=%6llx\n",
				item->index,
				group - pd->group_index, pd->n_groups, group,
				base_off, end_off-base_off );
			enumError err
			    = read_part_gdata( sf, item->index, group, end_off-base_off, pd );
			if (err)
			    return err;
		    }

		    if ( end_off > overlap2 )
			 end_off = overlap2;

		    noPRINT("> READ PART DATA:"
			    " %llx .. %llx -> %llx + %llx, base = %9llx + %6x\n",
				overlap1, end_off,
				overlap1 - base_off, end_off - overlap1,
				base_off, wia->gdata_used );
		    memcpy( buf + (overlap1-off),
			    wia->gdata + ( overlap1 - base_off ),
			    end_off - overlap1 );
		    overlap1 = end_off;
		}
	    }
	    break;


	  default:
	    return ERROR0(ERR_INTERNAL,0);
	}
      }
    }
    return ERR_OK;
}

//
///////////////////////////////////////////////////////////////////////////////
///////////////			DataBlockWIA()			///////////////
///////////////////////////////////////////////////////////////////////////////

off_t DataBlockWIA
	( SuperFile_t * sf, off_t off, size_t hint_align, off_t * block_size )
{
    // [[2do]] [datablock] : analyze chunks

    ASSERT(sf);
    ASSERT(sf->wia);

    wia_controller_t * wia = sf->wia;
    if (!wia->is_valid)
	return DataBlockStandard(sf,off,hint_align,block_size);

    const wd_memmap_item_t * item = wia->memmap.item;
    const wd_memmap_item_t * item_end = item + wia->memmap.used;

    for ( ; item < item_end && off >= item->offset + item->size; item++ )
	PRINT("%llx %llx+%llx\n",(u64)off,item->offset,item->size);

    if ( off < item->offset )
	 off = item->offset;

    if (block_size)
    {
	if ( hint_align < HD_BLOCK_SIZE )
	    hint_align = HD_BLOCK_SIZE;

	item_end--;
	while ( item < item_end )
	{
	    // [[2do]] this loops ends always with item==item_end
	    if ( item[1].offset - (item->offset + item->size) >= hint_align )
		break;
	    item++;
	}
	*block_size = item->offset + item->size - off;
    }

    return off;
}

//
///////////////////////////////////////////////////////////////////////////////
///////////////			setup read WIA			///////////////
///////////////////////////////////////////////////////////////////////////////

enumError SetupReadWIA 
(
    struct SuperFile_t	* sf		// file to setup
)
{
    PRINT("#W# SetupReadWIA(%p) file=%d/%p, wia=%p wbfs=%p v=%s/%s\n",
		sf, GetFD(&sf->f), GetFP(&sf->f),
		sf->wia, sf->wbfs,
		PrintVersionWIA(0,0,WIA_VERSION_READ_COMPATIBLE),
		PrintVersionWIA(0,0,WIA_VERSION) );
    ASSERT(sf);

    if (sf->wia)
	return ERROR0(ERR_INTERNAL,0);


    //----- setup controller

    wia_controller_t * wia = CALLOC(1,sizeof(*wia));
    sf->wia = wia;
    wia->gdata_group = wia->gdata_part = -1;  // reset gdata
    wia->encrypt = encoding & ENCODE_ENCRYPT || !( encoding & ENCODE_DECRYPT );

    AllocBufferWIA(wia,WIA_BASE_CHUNK_SIZE,false,false);


    //----- read and check file header
    
    wia_file_head_t *fhead = &wia->fhead;
    enumError err = ReadAtF(&sf->f,0,fhead,sizeof(*fhead));
    if (err)
	return err;

    const bool is_wia = IsWIA(fhead,sizeof(*fhead),0,0,0);
    wia->is_rvz = !memcmp(fhead->magic,RVZ_MAGIC,sizeof(fhead->magic));
    wia_ntoh_file_head(fhead,fhead);
    if ( !is_wia || fhead->disc_size > MiB )
	return ERROR0(ERR_WIA_INVALID,"Invalid file header: %s\n",sf->f.fname);

    const enumOFT oft	= wia->is_rvz ? OFT_RVZ : OFT_WIA;
    ccp fmt_name	= wia->is_rvz ? "RVZ" : "WIA";
    const u32 version	= wia->is_rvz ? RVZ_VERSION : WIA_VERSION;
    const u32 version_read_compatible
			= wia->is_rvz ? RVZ_VERSION_READ_COMPATIBLE
				      : WIA_VERSION_READ_COMPATIBLE;

    if ( version < fhead->version_compatible
	|| fhead->version < version_read_compatible )
    {
	return ERROR0(ERR_WIA_INVALID,
		"%s version %s is not supported (compatible %s .. %s): %s\n",
		fmt_name,
		PrintVersionWIA(0,0,fhead->version),
		PrintVersionWIA(0,0,version_read_compatible),
		PrintVersionWIA(0,0,version),
		sf->f.fname );
    }


    //----- check file size

    if ( sf->f.st.st_size < fhead->wia_file_size )
	SetupSplitWFile(&sf->f,oft,0);

    if ( sf->f.st.st_size != fhead->wia_file_size )
	return ERROR0(ERR_WIA_INVALID,
		"Wrong file size %llu (%llu expected): %s\n",
		(u64)sf->f.st.st_size, fhead->wia_file_size, sf->f.fname );


    //----- read and check disc info

    DASSERT( fhead->disc_size   <= tempbuf_size );
    DASSERT( sizeof(wia_disc_t) <= tempbuf_size );

    memset(tempbuf,0,sizeof(wia_disc_t));
    ReadAtF(&sf->f,sizeof(*fhead),tempbuf,fhead->disc_size);
    if (err)
	return err;

    sha1_hash_t hash;
    SHA1(tempbuf,fhead->disc_size,hash);
    if (memcmp(hash,fhead->disc_hash,sizeof(hash)))
	return ERROR0(ERR_WIA_INVALID,
	    "Hash error for disc area: %s\n",sf->f.fname);

    wia_disc_t *disc = &wia->disc;
    wia_ntoh_disc(disc,(wia_disc_t*)tempbuf);

    if ( wia->is_rvz && disc->chunk_size < WIA_BASE_CHUNK_SIZE )
    {
	// RVZ allows small chunks: a power of 2 and at least 32 KiB.
	// Some of them are joined to the 2 MiB that 'gdata' needs at least.

	if ( disc->chunk_size < RVZ_MIN_CHUNK_SIZE
		|| disc->chunk_size & disc->chunk_size - 1 )
	{
	    return ERROR0(ERR_WIA_INVALID,
		"Invalid RVZ chunk size %u: %s\n", disc->chunk_size, sf->f.fname );
	}

	AllocBufferRVZ(wia,disc->chunk_size);
    }
    else
    {
	AllocBufferWIA(wia,disc->chunk_size,false,false);
	if ( wia->chunk_size != disc->chunk_size )
	    return ERROR0(ERR_WIA_INVALID,
		"Only multiple of %s, but not %s, are supported as a chunk size: %s\n",
		wd_print_size_1024(0,0,wia->chunk_size,false),
		wd_print_size_1024(0,0,disc->chunk_size,false), sf->f.fname );
    }


    //----- read and check partition header

    const u32 load_part_size = disc->part_t_size * disc->n_part;
    if ( load_part_size > tempbuf_size )
	return ERROR0(ERR_WIA_INVALID,
	    "Total partition header size too large: %s\n",sf->f.fname);

    ReadAtF(&sf->f,disc->part_off,tempbuf,load_part_size);
    if (err)
	return err;

    SHA1(tempbuf,load_part_size,hash);
    if (memcmp(hash,disc->part_hash,sizeof(hash)))
	return ERROR0(ERR_WIA_INVALID,
	    "Hash error for partition header: %s\n",sf->f.fname);

    wia->part = CALLOC(disc->n_part,sizeof(wia_part_t));

    int ip;
    const u8 * src = tempbuf;
    int shortage = sizeof(wia_part_t) - disc->part_t_size;
    for ( ip = 0; ip < disc->n_part; ip++ )
    {
	wia_part_t *part = wia->part + ip;
	wia_ntoh_part(part,(wia_part_t*)src);
	if ( shortage > 0 )
	    memset( (u8*)part + disc->part_t_size, 0, shortage );
	src += disc->part_t_size;
    }


    //----- check compression method

    if ( wia->is_rvz ? disc->compression == WD_COMPR_PURGE
		     : disc->compression == WD_COMPR_ZSTD )
    {
	return ERROR0(ERR_WIA_INVALID,
		"Compression method #%u (%s) is not allowed for %s: %s\n",
		disc->compression,
		wd_get_compression_name(disc->compression,"unknown"),
		fmt_name, sf->f.fname );
    }

    switch ((wd_compression_t)disc->compression)
    {
	case WD_COMPR__N:
	case WD_COMPR_NONE:
	case WD_COMPR_PURGE:
	    // nothing to do
	    break;

	case WD_COMPR_ZSTD:
	 #ifndef HAVE_ZSTD
	    return ERROR0(ERR_NOT_IMPLEMENTED,
		"This RVZ uses the compression method ZSTD, but this build"
		" has no `zstd´ support: %s\n",sf->f.fname);
	 #endif
	    break;

	case WD_COMPR_BZIP2:
	 #ifdef NO_BZIP2
	    return ERROR0(ERR_NOT_IMPLEMENTED,
			"No bzip2 support for this release! Sorry!\n");
	 #else
	    wia->memory_usage += CalcMemoryUsageBZIP2(disc->compr_level,false);
	    PRINT("DISABLE CACHE & OPEN STREAM\n");
	    ClearCache(&sf->f);
	    OpenStreamWFile(&sf->f);
	 #endif
	    break;

	case WD_COMPR_LZMA:
	    wia->memory_usage += CalcMemoryUsageLZMA(disc->compr_level,false);
	    break;

	case WD_COMPR_LZMA2:
	    wia->memory_usage += CalcMemoryUsageLZMA2(disc->compr_level,false);
	    break;

	default:
	    return ERROR0(ERR_NOT_IMPLEMENTED,
			"No support for compression method #%u (%x/hex, %s)\n",
			disc->compression, disc->compression,
			wd_get_compression_name(disc->compression,"unknown") );
    }


    //----- read and check raw data table

    PRINT("** RAW DATA TABLE: n=%u, off=%llx, size=%x\n",
		disc->n_raw_data, disc->raw_data_off, disc->raw_data_size );

    if (disc->n_raw_data)
    {
	wia->raw_data_used = disc->n_raw_data;
	const u32 raw_data_len = wia->raw_data_used * sizeof(wia_raw_data_t);
	wia->raw_data = MALLOC(raw_data_len);

	err = read_data( sf, disc->raw_data_off, disc->raw_data_size,
			 0, wia->raw_data, raw_data_len );
	if (err)
	    return err;

	wia->memory_usage += wia->raw_data_size * sizeof(*wia->raw_data);
    }


    //----- read and check group table

    PRINT("** GROUP TABLE: n=%u, off=%llx, size=%x\n",
		disc->n_groups, disc->group_off, disc->group_size );

    if (disc->n_groups)
    {
	wia->group_used = disc->n_groups;
	const u32 group_len = wia->group_used * sizeof(wia_group_t);
	wia->group = MALLOC(group_len);

	if (wia->is_rvz)
	{
	    // split the list into 'wia_group_t' and 'rvz_packed_size'

	    const u32 rvz_len = wia->group_used * sizeof(rvz_group_t);
	    rvz_group_t * rvz_group = MALLOC(rvz_len);
	    err = read_data( sf, disc->group_off, disc->group_size,
				0, rvz_group, rvz_len );
	    if (!err)
	    {
		wia->rvz_packed = MALLOC( wia->group_used * sizeof(*wia->rvz_packed) );
		u32 i;
		for ( i = 0; i < wia->group_used; i++ )
		{
		    wia->group[i].data_off4 = rvz_group[i].data_off4;
		    wia->group[i].data_size = rvz_group[i].data_size;
		    wia->rvz_packed[i] = ntohl(rvz_group[i].rvz_packed_size);
		}
	    }
	    FREE(rvz_group);
	}
	else
	    err = read_data( sf, disc->group_off, disc->group_size,
			 0, wia->group, group_len );
	if (err)
	    return err;

	wia->memory_usage += wia->group_size * sizeof(*wia->group);
    }


    //----- setup memory map

    wd_memmap_item_t * it;

    it = wd_insert_memmap(&wia->memmap,WIA_MM_HEADER_DATA,0,sizeof(disc->dhead));
    DASSERT(it);
    it->data = disc->dhead;
    snprintf(it->info,sizeof(it->info),"Disc header");

    it = wd_insert_memmap(&wia->memmap,WIA_MM_EOF,wia->fhead.iso_file_size,0);
    DASSERT(it);
    snprintf(it->info,sizeof(it->info),"--- end of file ---");
    
    const int g_fw = sprintf(iobuf,"%u",disc->n_groups);

    //----- setup memory map: partitions

    wia_part_t * part = wia->part;
    for ( ip = 0; ip < disc->n_part; ip++, part++ )
    {
	int id;
	for ( id = 0; id < sizeof(part->pd)/sizeof(part->pd[0]); id++ )
	{
	    wia_part_data_t * pd = part->pd + id;
	    const u64 size = pd->n_sectors * (u64)WII_SECTOR_SIZE;
	    if (size)
	    {
		it = wd_insert_memmap(&wia->memmap,WIA_MM_PART_GDATA_0+id,
				pd->first_sector * (u64)WII_SECTOR_SIZE, size );
		DASSERT(it);
		it->index = ip;
		const u64 compr_size = calc_group_size(wia,pd->group_index,pd->n_groups);
		snprintf(it->info,sizeof(it->info),
				"Part%3u,%5u chunk%s @%0*u, %s -> %s",
				it->index,
				pd->n_groups, pd->n_groups == 1 ? " " : "s",
				g_fw, pd->group_index,
				wd_print_size_1024(0,0,size,true),
				wd_print_size_1024(0,0,compr_size,true) );
	    }
	}
    }


    //----- setup memory map: raw data

    for ( ip = 0; ip < wia->raw_data_used; ip++ )
    {
	wia_raw_data_t * rd = wia->raw_data + ip;
	const u64 size = ntoh64(rd->raw_data_size);
	it = wd_insert_memmap(&wia->memmap,WIA_MM_RAW_GDATA,
				ntoh64(rd->raw_data_off), size );
	DASSERT(it);
	it->index = ip;
	const u32 group_index = ntohl(rd->group_index);
	const u32 n_groups = ntohl(rd->n_groups);
	const u64 compr_size = calc_group_size(wia,group_index,n_groups);
	snprintf(it->info,sizeof(it->info),
			"RAW%4u,%5u chunk%s @%0*u, %s -> %s",
			it->index,
			n_groups, n_groups == 1 ? " " : "s",
			g_fw, group_index,
			wd_print_size_1024(0,0,size,true),
			wd_print_size_1024(0,0,compr_size,true) );
    }

    
    //----- logging

    if ( verbose > 2 )
    {
	printf("  Compression mode: %s (method %s, level %d, chunk size %s, mem ~%u MiB)\n",
		wd_print_compression(0,0,disc->compression,
				disc->compr_level,disc->chunk_size,2),
		wd_get_compression_name(disc->compression,"?"),
		(int)disc->compr_level,
		wd_print_size_1024(0,0,disc->chunk_size,false),
		( wia->memory_usage + MiB/2 ) / MiB );
	fflush(0);
    }

    if ( logging > 0 )
    {
	printf("\n%s memory map:\n\n",fmt_name);
	wd_print_memmap(stdout,3,&wia->memmap);
	putchar('\n');
    }


    //----- finish setup

    sf->file_size = fhead->iso_file_size;
    wia->is_valid = true;
    SetupIOD(sf,oft,oft);

    return ERR_OK;
}

//
///////////////////////////////////////////////////////////////////////////////
///////////////			  write helpers			///////////////
///////////////////////////////////////////////////////////////////////////////

static wia_segment_t * calc_segments
(
    wia_segment_t	* seg,		// destination segment pointer
    void		* seg_end,	// end of segment space
    const void		* src_ptr,	// pointer to source
    u32			src_size	// size of source
)
{
    DASSERT( seg );
    DASSERT( seg_end );
    DASSERT( src_ptr );
    DASSERT( src_size >= 8 );
    DASSERT( !(src_size&3) );

    const u32 * src = (u32*)src_ptr;
    const u32 * src_end  = src + src_size/4;
    while ( src_end > src && !src_end[-1] )
	src_end--;
    const u32 * src_end2 = src + 2 >= src_end ? src : src_end - 2;
    noPRINT("SRC: %p, end=%zx,%zx\n", src, src_end2-src, src_end-src );

    while ( src < src_end )
    {
	// skip null data
	while ( src < src_end && !*src )
	    src++;
	if ( src == src_end )
	    break;
	const u32 * src_beg = src;

	// find next hole
	while ( src < src_end2 )
	{
	    if (src[2])
		src += 3;
	    else if (src[1])
		src += 2;
	    else if (src[0])
		src++;
	    else
		break;
	}
	if ( src >= src_end2 )
	    src = src_end;

	const u32 offset	= (u8*)src_beg - (u8*)src_ptr;
	seg->offset		= htonl(offset);
	const u32 size		= (u8*)src - (u8*)src_beg;
	seg->size		= htonl(size);
	noPRINT("SEG: %p: %x+%x\n",seg,offset,size);

	DASSERT(!(size&3));
	DASSERT( seg->data + size < (u8*)seg_end );
	memcpy(seg->data,src_beg,size);
	seg = (wia_segment_t*)( seg->data + size );
    }

    if ( (u8*)seg > (u8*)seg_end )
	ERROR0(ERR_INTERNAL,"buffer overflow");

    return seg;
}

///////////////////////////////////////////////////////////////////////////////

static enumError write_data
(
    struct SuperFile_t	* sf,		// destination file
    wia_except_list_t	* except,	// NULL or exception list
    const void		* data_ptr,	// NULL or u32-aligned pointer to data
    u32			data_size,	// size of data, u32-aligned
    int			group,		// >=0: write group data
    u32			* write_count	// not NULL: store written data count
)
{
    DASSERT( sf );
    DASSERT(data_ptr);
    DASSERT(!(data_size&3));

    wia_controller_t * wia = sf->wia;
    DASSERT(wia);

    u32 except_size = except ? calc_except_size(except,wia->chunk_groups) : 0;
    TRACE_IF( except_size > wia->chunk_groups * sizeof(wia_except_list_t),
		"%zd exceptions in group %d, size=%u=0x%x\n",
		( except_size - wia->chunk_groups * sizeof(wia_except_list_t) )
			/ sizeof(wia_exception_t),
		group, except_size, except_size );

    DefineProgressChunkSF(sf,data_size,data_size+except_size);

    u32 written = 0;
    switch((wd_compression_t)wia->disc.compression)
    {
      //----------------------------------------------------------------------

      case WD_COMPR_NONE:
      {
	if (except_size)
	{
	    except_size = except_size + 3 & ~(u32)3; // u32 alignment
	    enumError err = WriteAtF( &sf->f, wia->write_data_off, except, except_size );
	    if (err)
		return err;
	    written += except_size;
	}

	if (data_size)
	{
	    enumError err = WriteAtF( &sf->f, wia->write_data_off + except_size,
					data_ptr, data_size );
	    if (err)
		return err;
	    written += data_size;
	}

	noPRINT(">> WRITE NONE: %9llx, %6x+%6x => %6x, grp %d\n",
		    wia->write_data_off, except_size, data_size, written, group );
      }
      break;

      //----------------------------------------------------------------------

      case WD_COMPR_PURGE:
      {
	if (except_size)
	{
	    except_size = except_size + 3 & ~(u32)3; // u32 alignment
	    if ( (u8*)except != tempbuf )
		memmove(tempbuf,except,except_size);
	}

	wia_segment_t * seg1 = (wia_segment_t*)(tempbuf+except_size);
	wia_segment_t * seg2
	    = calc_segments( seg1, tempbuf + tempbuf_size,
				data_ptr, data_size );

	if ( except_size || seg2 > seg1+1 )
	{
	    written = except_size + ( (ccp)seg2 - (ccp)seg1 );
	    SHA1(tempbuf,written,tempbuf+written);
	    written += WII_HASH_SIZE;

	    enumError err = WriteAtF( &sf->f, wia->write_data_off, tempbuf, written );
	    if (err)
		return err;
	}

	noPRINT(">> WRITE PURGE: %9llx, %6x+%6x => %6x, grp %d\n",
		    wia->write_data_off, except_size, data_size, written, group );
      }
      break;

      //----------------------------------------------------------------------

      case WD_COMPR_BZIP2:
 #ifdef NO_BZIP2
	return ERROR0(ERR_NOT_IMPLEMENTED,
			"No WIA/BZIP2 support for this release! Sorry!\n");
 #else
      {
	ASSERT(sf->f.fp);
	enumError err = SeekF(&sf->f,wia->write_data_off);
	if (err)
	    return err;

	BZIP2_t bz;
	err = EncBZIP2_Open(&bz,&sf->f,opt_compr_level);
	if (err)
	    return err;

	err = EncBZIP2_Write(&bz,except,except_size);
	if (err)
	    return err;

	err = EncBZIP2_Write(&bz,data_ptr,data_size);
	if (err)
	    return err;

	err = EncBZIP2_Close(&bz,&written);
	if (err)
	    return err;

	noPRINT(">> WRITE BZIP2: %9llx, %6x+%6x => %6x, grp %d\n",
		    wia->write_data_off, except_size, data_size, written, group );

	sf->f.max_off = wia->write_data_off + written;
      }
      break;
 #endif // !NO_BZIP2

      //----------------------------------------------------------------------

      case WD_COMPR_LZMA:
      case WD_COMPR_LZMA2:
      {
	enumError err = SeekF(&sf->f,wia->write_data_off);
	if (err)
	    return err;

	DataArea_t area[3], *ap = area;
	if (except_size)
	{
	    ap->data = (u8*)except;
	    ap->size = except_size;
	    ap++;
	}
	if (data_size)
	{
	    ap->data = data_ptr;
	    ap->size = data_size;
	    ap++;
	}
	ap->data = 0;

	DataList_t list;
	SetupDataList(&list,area);

	err = wia->disc.compression == WD_COMPR_LZMA
		? EncLZMA_List2File (0,sf,opt_compr_level,false,true,&list,&written)
		: EncLZMA2_List2File(0,sf,opt_compr_level,false,true,&list,&written);
	if (err)
	    return err;

	noPRINT(">> WRITE LZMA: %9llx, %6x+%6x => %6x, grp %d\n",
		    wia->write_data_off, except_size, data_size, written, group );
      }
      break;

      //----------------------------------------------------------------------

      case WD_COMPR_ZSTD:
 #ifndef HAVE_ZSTD
	return ERROR0(ERR_NOT_IMPLEMENTED,
			"No ZSTD support for this build! Sorry!\n");
 #else
      {
	if (!wia->zstd_cctx)
	{
	    wia->zstd_cctx = ZSTD_createCCtx();
	    if (!wia->zstd_cctx)
		return ERROR0(ERR_OUT_OF_MEMORY,"Can't create ZSTD context.\n");
	}
	ZSTD_CCtx * cctx = wia->zstd_cctx;
	ZSTD_CCtx_reset(cctx,ZSTD_reset_session_only);
	ZSTD_CCtx_setParameter(cctx,ZSTD_c_compressionLevel,wia->disc.compr_level);

	// Tell zstd the size in advance: It selects its parameters by level
	// and size, and the ones for an unknown size compress small chunks
	// about 3% worse. The size isn't stored, the group table has it.
	ZSTD_CCtx_setParameter(cctx,ZSTD_c_contentSizeFlag,0);
	ZSTD_CCtx_setPledgedSrcSize(cctx,(u64)except_size+data_size);

	const u32 out_size = ZSTD_compressBound( except_size + data_size ) + 0x400;
	ZSTD_outBuffer out
		= { need_buf(&wia->zstd_buf,&wia->zstd_buf_size,out_size), out_size, 0 };
	ZSTD_inBuffer in1 = { except, except_size, 0 };
	ZSTD_inBuffer in2 = { data_ptr, data_size, 0 };

	size_t stat = 0;
	if (except_size)
	    stat = ZSTD_compressStream2(cctx,&out,&in1,ZSTD_e_continue);
	if (!ZSTD_isError(stat))
	    stat = ZSTD_compressStream2(cctx,&out,&in2,ZSTD_e_end);
	if ( ZSTD_isError(stat) || stat || in1.pos != in1.size || in2.pos != in2.size )
	    return ERROR0(ERR_WRITE_FAILED,
			"Error while compressing data with ZSTD (%s): %s\n",
			ZSTD_isError(stat) ? ZSTD_getErrorName(stat) : "buffer full",
			sf->f.fname );

	written = out.pos;
	enumError err = WriteAtF( &sf->f, wia->write_data_off, out.dst, written );
	if (err)
	    return err;
      }
      break;
 #endif // HAVE_ZSTD

      //----------------------------------------------------------------------

      // no default case defined
      //	=> compiler checks the existence of all enum values

      case WD_COMPR__N:
	ASSERT(0);
    }


    if ( group >= 0 && group < wia->group_used )
    {
	// RVZ marks each group that isn't stored with method NONE
	const u32 flag = wia->is_rvz && written
				&& wia->disc.compression != WD_COMPR_NONE
			? RVZ_COMPRESSED_FLAG : 0;

	wia_group_t * grp = wia->group + group;
	grp->data_off4 = htonl( written ? wia->write_data_off >> 2 : 0 );
	grp->data_size = htonl( written | flag );
    }

    wia->write_data_off += written + 3 & ~3;
    if ( sf->f.bytes_written > wia->disc.chunk_size )
	sf->progress_trigger++;

    if (write_count)
	*write_count = written;

    return ERR_OK;
}

///////////////////////////////////////////////////////////////////////////////

static enumError write_raw_data
(
    // Write raw data, that begins at a chunk boundary, to 1 or more groups.
    // Only RVZ with a chunk size below 2 MiB needs more than 1 group.

    struct SuperFile_t	* sf,		// destination file
    const void		* data_ptr,	// u32-aligned pointer to data
    u32			data_size,	// size of data
    int			group		// index of first group
)
{
    DASSERT(sf);
    DASSERT(sf->wia);
    wia_controller_t * wia = sf->wia;

    if ( wia->sub_chunks <= 1 )
	return write_data(sf,0,data_ptr,data_size,group,0);

    const u8 * data = data_ptr;
    while ( data_size > 0 )
    {
	const u32 size = data_size < wia->file_chunk_size
		       ? data_size : wia->file_chunk_size;
	enumError err = write_data(sf,0,data,size,group++,0);
	if (err)
	    return err;
	data += size;
	data_size -= size;
    }
    return ERR_OK;
}

///////////////////////////////////////////////////////////////////////////////

static enumError write_part_chunks
(
    // Write the data of a partition group as RVZ chunks smaller than 2 MiB.
    // Each chunk gets its own exception list with offsets relative to it.

    struct SuperFile_t	* sf,		// destination file
    const wia_except_list_t * except,	// the exception list of the 2 MiB
    const u8		* data,		// decrypted data without hashes
    u32			data_size,	// size of data
    int			group		// index of first group
)
{
    DASSERT(sf);
    DASSERT(sf->wia);
    DASSERT(except);
    wia_controller_t * wia = sf->wia;
    DASSERT( wia->sub_chunks > 1 && wia->chunk_groups == 1 );

    const u32 chunk_sectors   = wia->file_chunk_size / WII_SECTOR_SIZE;
    const u32 chunk_data_size = chunk_sectors * WII_SECTOR_DATA_SIZE;
    const u32 chunk_hash_size = chunk_sectors * WII_SECTOR_HASH_SIZE;

    const u32 n_except = ntohs(except->n_exceptions);
    const u32 list_size = sizeof(wia_except_list_t)
			+ n_except * sizeof(wia_exception_t) + 4;
    wia_except_list_t * list
	= (wia_except_list_t*)need_buf(&wia->rvz_buf,&wia->rvz_buf_size,list_size);

    u32 hash_off;
    for ( hash_off = 0; data_size > 0; hash_off += chunk_hash_size, group++ )
    {
	const wia_exception_t * src = except->exception;
	const wia_exception_t * end = src + n_except;
	wia_exception_t * dest = list->exception;
	for ( ; src < end; src++ )
	{
	    const u32 off = ntohs(src->offset);
	    if ( off >= hash_off && off < hash_off + chunk_hash_size )
	    {
		dest->offset = htons( off - hash_off );
		memcpy(dest->hash,src->hash,sizeof(dest->hash));
		dest++;
	    }
	}
	list->n_exceptions = htons( dest - list->exception );
	memset(dest,0,4); // no garbage data behind the list

	const u32 size = data_size < chunk_data_size ? data_size : chunk_data_size;
	enumError err = write_data(sf,list,data,size,group,0);
	if (err)
	    return err;
	data += size;
	data_size -= size;
    }
    return ERR_OK;
}

///////////////////////////////////////////////////////////////////////////////
///////////////////////////////////////////////////////////////////////////////

static enumError write_part_data
(
    struct SuperFile_t	* sf		// destination file
)
{
    DASSERT(sf);
    DASSERT(sf->wia);

    wia_controller_t * wia = sf->wia;
    DASSERT( wia->gdata_group >= 0 && wia->gdata_group < wia->group_used );
    DASSERT( wia->gdata_part  >= 0 && wia->gdata_part  < wia->disc.n_part );


    //----- decrypt and split data

    wd_disc_t * wdisc = wia->wdisc;
    ASSERT(wdisc);
    ASSERT( wia->gdata_part < wdisc->n_part );
    wd_part_t * wpart = wdisc->part + wia->gdata_part;

 #if WATCH_GROUP >= 0 && defined(TEST)
    if ( wia->gdata_group == WATCH_GROUP )
    {
	PRINT("##### WATCH GROUP #%u #####\n",WATCH_GROUP);
	FILE * f = fopen("pool/write.all.dump","wb");
	if (f)
	{
	    HexDump(f,0,0,9,16,wia->gdata,wia->chunk_size);
	    fclose(f);
	}
    }
 #endif

    u8 * hashtab0 = tempbuf + tempbuf_size - WII_GROUP_HASH_SIZE * wia->chunk_groups;
    if ( wpart->is_encrypted )
	wd_decrypt_sectors(0,&wia->akey,
			wia->gdata,wia->gdata,hashtab0,wia->chunk_sectors);
    else
	wd_split_sectors(wia->gdata,wia->gdata,hashtab0,wia->chunk_sectors);

 #if WATCH_GROUP >= 0 && defined(TEST)
    if ( wia->gdata_group == WATCH_GROUP )
    {
	FILE * f = fopen("pool/write.split.dump","wb");
	if (f)
	{
	    HexDump(f,0,0,9,16,wia->gdata,WII_GROUP_DATA_SIZE*wia->chunk_groups);
	    fclose(f);
	}

	f = fopen("pool/write.hash.dump","wb");
	if (f)
	{
	    int g;
	    for ( g = 0; g < wia->chunk_groups; g++ )
	    {
		HexDump(f,0,0,9,16,hashtab0+WII_GROUP_HASH_SIZE*g,WII_GROUP_HASH_SIZE);
		fprintf(f,"---\f\n");
	    }
	    fclose(f);
	}
    }
 #endif


    //----- setup exceptions

    u8 * gdata = wia->gdata;
    u8 * hashtab1 = hashtab0;
    wia_except_list_t * except_list = (wia_except_list_t*)tempbuf;

    int g;
    for ( g = 0;
	  g < wia->chunk_groups;
	  g++, gdata += WII_GROUP_DATA_SIZE, hashtab1 += WII_GROUP_HASH_SIZE )
    {
	u8 hashtab2[WII_GROUP_HASH_SIZE];
	memset(hashtab2,0,sizeof(hashtab2));
	wd_calc_group_hashes(gdata,hashtab2,0,0);

     #if WATCH_GROUP >= 0 && defined(TEST)
	if ( wia->gdata_group == WATCH_GROUP && g == WATCH_SUB_GROUP )
	{
	    FILE * f = fopen("pool/write.calc.dump","wb");
	    if (f)
	    {
		HexDump(f,0,0,9,16,hashtab2,WII_GROUP_HASH_SIZE);
		fclose(f);
	    }
	}
     #endif

	int is;
	wia_exception_t * except = except_list->exception;
	for ( is = 0; is < WII_GROUP_SECTORS; is++ )
	{
	    const u8 * sect1 = hashtab1 + is * WII_SECTOR_HASH_SIZE;
	    const u8 * sect2 = hashtab2 + is * WII_SECTOR_HASH_SIZE;

	    // The calculated hash block has zeroed padding. The padding areas
	    // are 0x14 and 0x20 bytes long, so the last exception of each area
	    // is placed to end with it and may overlap its predecessor.

	    u32 off;
	    for ( off = 0; off < WII_SECTOR_HASH_SIZE; off += WII_HASH_SIZE )
	    {
		if ( off > WII_SECTOR_HASH_SIZE - WII_HASH_SIZE )
		    off = WII_SECTOR_HASH_SIZE - WII_HASH_SIZE;
		else if ( off > offsetof(wd_part_sector_t,h2) - WII_HASH_SIZE
		       && off < offsetof(wd_part_sector_t,h2) )
		    off = offsetof(wd_part_sector_t,h2) - WII_HASH_SIZE;

		if (memcmp(sect1+off,sect2+off,WII_HASH_SIZE))
		{
		    except->offset = htons( sect1 + off - hashtab1 );
		    memcpy(except->hash,sect1+off,sizeof(except->hash));
		    except++;
		}
	    }
	}
	except_list->n_exceptions = htons( except - except_list->exception );
	memset(except,0,sizeof(*except)); // no garbage data
	noPRINT_IF( except > except_list->exception,
			" + %zu excpetions in group %u.%u\n",
			except - except_list->exception,
			wia->gdata_group, g );

     #if WATCH_GROUP >= 0 && defined(TEST)
	if ( wia->gdata_group == WATCH_GROUP && g == WATCH_SUB_GROUP
		&& except > except_list->exception )
	{
	    FILE * f = fopen("pool/write.except.dump","wb");
	    if (f)
	    {
		const size_t sz = sizeof(wia_exception_t);
		HexDump(f,0,0,9,sz,except_list,sizeof(except_list));
		HexDump(f,0,0,9,sz,except_list->exception,
				(except - except_list->exception) * sz );
		fclose(f);
	    }
	}
     #endif

	except_list = (wia_except_list_t*)except;
	DASSERT( (u8*)except_list < hashtab0 );
    }
    noPRINT("## exc=%p,%p, gdata=%p, hash=%p\n",
		except_list, except_list, gdata, hashtab1 );


    //----- write data

    const u32 data_size = wia->gdata_used / WII_SECTOR_SIZE * WII_SECTOR_DATA_SIZE;
    return wia->sub_chunks > 1
	? write_part_chunks( sf, (wia_except_list_t*)tempbuf, wia->gdata,
				data_size, wia->gdata_group )
	: write_data( sf, (wia_except_list_t*)tempbuf, wia->gdata,
				data_size, wia->gdata_group, 0 );
}

///////////////////////////////////////////////////////////////////////////////

static enumError write_cached_gdata
(
    struct SuperFile_t	* sf,		// destination file
    int			new_part	// >=0: index of new partition
)
{
    DASSERT(sf);
    DASSERT(sf->wia);
    wia_controller_t * wia = sf->wia;

    enumError err = ERR_OK;
    if ( wia->gdata_group >= 0 && wia->gdata_group < wia->group_used )
    {
	if ( wia->gdata_part < 0 || wia->gdata_part >= wia->disc.n_part )
	{
	    err = write_raw_data(sf,wia->gdata,wia->gdata_used,wia->gdata_group);
	}
	else
	{
	    err = write_part_data(sf);
	}
    }

    // setup empty gdata

    wia->gdata_group = -1;

    // A sector of a partition that the source doesn't supply reads as zeros
    // in a plain ISO, and the image shall decode to exactly that ISO. So
    // 'gdata' is prefilled with zeros. They aren't a valid encrypted sector,
    // and write_part_data() stores them as data with hash exceptions.
    //
    // WIA without compression is the exception (!keep_zeros), because that
    // data can't be purged and would enlarge the file a lot. There 'gdata' is
    // prefilled with an empty encrypted sector, which is stored as zeros.

    if ( new_part < 0 )
    {
	memset(wia->gdata,0,wia->gdata_size);
	wia->gdata_part = -1;
	return err;
    }

    DASSERT( new_part < wia->disc.n_part );
    const bool new_key = wia->gdata_part != new_part;
    if (new_key)
    {
	wia->gdata_part = new_part;
	wd_aes_set_key(&wia->akey,wia->part[new_part].part_key);
    }

    if (wia->keep_zeros)
    {
	memset(wia->gdata,0,wia->gdata_size);
	return err;
    }

    if (new_key)
    {
	if (!empty_decrypted_sector_initialized)
	{
	    PRINT("SETUP empty_decrypted_sector\n");
	    empty_decrypted_sector_initialized = true;

	    wd_part_sector_t * empty = &empty_decrypted_sector;
	    memset(empty,0,sizeof(empty_decrypted_sector));

	    int i;
	    SHA1(empty->data[0],WII_H0_DATA_SIZE,empty->h0[0]);
	    for ( i = 1; i < WII_N_ELEMENTS_H0; i++ )
		memcpy(empty->h0[i],empty->h0[0],WII_HASH_SIZE);

	    SHA1(empty->h0[0],sizeof(empty->h0),empty->h1[0]);
	    for ( i = 1; i < WII_N_ELEMENTS_H1; i++ )
		memcpy(empty->h1[i],empty->h1[0],WII_HASH_SIZE);

	    SHA1(empty->h1[0],sizeof(empty->h1),empty->h2[0]);
	    for ( i = 1; i < WII_N_ELEMENTS_H2; i++ )
		memcpy(empty->h2[i],empty->h2[0],WII_HASH_SIZE);
	}

	if ( wia->wdisc && !wia->wdisc->part[new_part].is_encrypted )
	    memcpy(&wia->empty_sector,&empty_decrypted_sector,sizeof(wia->empty_sector));
	else
	    wd_encrypt_sectors(0,&wia->akey,
			&empty_decrypted_sector,0,&wia->empty_sector,1);
    }

    int i;
    u8 * dest = wia->gdata;
    for ( i = 0; i < wia->chunk_sectors; i++, dest += WII_SECTOR_SIZE )
	memcpy( dest, &wia->empty_sector, WII_SECTOR_SIZE );
    memset(wia->gdata_written,0,sizeof(wia->gdata_written));

    return err;
}

static enumError write_unused_part_groups
(
    // A group without data decodes to empty, but valid encrypted sectors.
    // With 'keep_zeros', the groups of a partition that were never written
    // must decode to zeros like the other unused sectors (see
    // write_cached_gdata()). All full groups of a partition get the same
    // data then, so it is stored only once and the other groups refer to it.

    struct SuperFile_t	* sf		// destination file
)
{
    DASSERT(sf);
    DASSERT(sf->wia);
    wia_controller_t * wia = sf->wia;
    DASSERT( wia->gdata_group < 0 );
    if (!wia->keep_zeros)
	return ERR_OK;

    int ip;
    for ( ip = 0; ip < wia->disc.n_part; ip++ )
    {
	int shared = -1; // first group of a full chunk of zeros

	int ipd;
	for ( ipd = 0; ipd < 2; ipd++ )
	{
	    const wia_part_data_t * pd = wia->part[ip].pd + ipd;

	    u32 base, sect;
	    for ( base = sect = 0; base < pd->n_groups;
			base += wia->sub_chunks, sect += wia->chunk_sectors )
	    {
		const u32 group = pd->group_index + base;
		u32 n_sub = pd->n_groups - base;
		if ( n_sub > wia->sub_chunks )
		     n_sub = wia->sub_chunks;
		DASSERT( group + n_sub <= wia->group_used );

		u32 i;
		for ( i = 0; i < n_sub; i++ )
		    if ( wia->group[group+i].data_size )
			break;
		if ( i < n_sub )
		    continue; // already written

		u32 n_sect = pd->n_sectors - sect;
		if ( n_sect > wia->chunk_sectors )
		     n_sect = wia->chunk_sectors;

		if ( n_sect == wia->chunk_sectors && shared >= 0 )
		{
		    memcpy( wia->group + group, wia->group + shared,
				n_sub * sizeof(*wia->group) );
		    continue;
		}

		enumError err = write_cached_gdata(sf,ip);
		if (err)
		    return err;
		wia->gdata_group = group;
		wia->gdata_used  = n_sect * WII_SECTOR_SIZE;
		err = write_cached_gdata(sf,-1);
		if (err)
		    return err;

		if ( n_sect == wia->chunk_sectors )
		    shared = group;
	    }
	}
    }
    return ERR_OK;
}

//
///////////////////////////////////////////////////////////////////////////////
///////////////			    WriteWIA()			///////////////
///////////////////////////////////////////////////////////////////////////////

enumError WriteWIA
(
    struct SuperFile_t	* sf,		// destination file
    off_t		off,		// file offset
    const void		* buf,		// source buffer
    size_t		count		// number of bytes to write
)
{
    ASSERT(sf);
    ASSERT(sf->wia);
    ASSERT(sf->wia->is_writing);

    TRACE("#W# -----\n");
    TRACE(TRACE_RDWR_FORMAT, "#W# WriteWIA()",
		GetFD(&sf->f), GetFP(&sf->f),
		(u64)off, (u64)off+count, count,
		off < sf->max_virt_off ? " <" : "" );
    TRACE(" - off = %llx,%llx\n",(u64)sf->f.file_off,(u64)sf->f.max_off);

    if (SIGINT_level>1)
	return ERR_INTERRUPT;

    wia_controller_t * wia = sf->wia;
    const u64 off2 = off + count;
    const wd_memmap_item_t * item = wia->memmap.item;
    const wd_memmap_item_t * item_end = item + wia->memmap.used;

    for ( ; item < item_end && item->offset < off2; item++ )
    {
      const u64 end = item->offset + item->size;
      noPRINT("> off=%llx..%llx, item=%llx..%llx\n", (u64)off, off2, item->offset, end );
      if ( item->offset < off2 && end > off )
      {
	u64 overlap1 = item->offset > off ? item->offset : off;
	const u64 overlap2 = end < off2 ? end : off2;
	noPRINT("   -> %llx..%llx\n",overlap1,overlap2);

	switch (item->mode)
	{
	 case WIA_MM_HEADER_DATA:
	 case WIA_MM_CACHED_DATA:
	    DASSERT(item->data);
	    noPRINT("> COPY DATA: %9llx .. %9llx\n",overlap1,overlap2);
	    memcpy(	(u8*)item->data + (overlap1-item->offset),
		    (ccp)buf + (overlap1-off),
		    overlap2 - overlap1 );
	    break;

	 case WIA_MM_GROWING:
	    return ERROR0(ERR_INTERNAL,0);
	    break; // [[2do]]

	    // ... fall through ...

	 case WIA_MM_RAW_GDATA:
	    {
		DASSERT( item->index >= 0 && item->index < wia->raw_data_used );
		wia_raw_data_t * rdata = wia->raw_data + item->index;
		while ( overlap1 < overlap2 )
		{
		    // align content on WII_SECTOR_SIZE!

		    const int base_sector = item->offset / WII_SECTOR_SIZE;
		    const int sector      = overlap1 / WII_SECTOR_SIZE - base_sector;
		    const int base_group  = sector / wia->chunk_sectors;
		    const int group       = base_group * wia->sub_chunks
					  + ntohl(rdata->group_index);

		    u64 base_off = base_sector * (u64)WII_SECTOR_SIZE
				 + base_group  * (u64)wia->chunk_size;
		    u64 end_off  = base_off + wia->chunk_size;
		    if ( end_off > end )
			 end_off = end;

		    noPRINT("\tWIA_MM_RAW_GDATA: s=%d,%d, g=%d,%d/%d, off=%llx..%llx/%llx\n",
			    base_sector, sector,
			    base_group, group, wia->group_used,
			    base_off, end_off, end );
		    DASSERT( base_group * wia->sub_chunks < ntohl(rdata->n_groups) );
		    DASSERT( group >= 0 && group < wia->group_used );

		    if ( group != wia->gdata_group )
		    {
			enumError err = write_cached_gdata(sf,-1);
			wia->gdata_group = group;
			wia->gdata_used  = end_off - base_off;
			noPRINT("----- SETUP RAW%4u GROUP %4u/%4u>%4u, off=%9llx, size=%6x\n",
				item->index, base_group, ntohl(rdata->n_groups), group,
				base_off, wia->gdata_used );
			if (err)
			    return err;
		    }

		    if ( end_off > overlap2 )
			 end_off = overlap2;

		    noPRINT("> COLLECT RAW DATA:"
			    " %llx .. %llx -> %llx + %llx, base = %9llx + %6x\n",
				overlap1, end_off,
				overlap1 - base_off, end_off - overlap1,
				base_off, wia->gdata_used );
		    memcpy( wia->gdata + ( overlap1 - base_off ),
			    (ccp)buf + (overlap1-off),
			    end_off - overlap1 );
		    overlap1 = end_off;
		}
	    }
	    break;

	 case WIA_MM_PART_GDATA_0:
	 case WIA_MM_PART_GDATA_1:
	    {
		DASSERT( item->index >= 0 && item->index < wia->disc.n_part );
		wia_part_t * part = wia->part + item->index;
		wia_part_data_t * pd = part->pd + ( item->mode - WIA_MM_PART_GDATA_0 );

		while ( overlap1 < overlap2 )
		{
		    const int base_group = ( overlap1 - item->offset ) / wia->chunk_size;
		    u64 base_off = item->offset + base_group * (u64)wia->chunk_size;
		    u64 end_off  = base_off + wia->chunk_size;
		    if ( end_off > end )
			 end_off = end;

		    const int group = base_group * wia->sub_chunks + pd->group_index;

		    if ( group != wia->gdata_group || item->index != wia->gdata_part )
		    {
			noPRINT("----- SETUP PART%3u GROUP %4u/%4u>%4u, off=%9llx, size=%6x\n",
				item->index,
				group - pd->group_index, pd->n_groups, group,
				base_off, wia->gdata_used );
			DASSERT( group >= 0 && group < wia->group_used );
			DASSERT( base_group >= 0
				&& base_group * wia->sub_chunks < pd->n_groups );

			enumError err = write_cached_gdata(sf,item->index);
			if (err)
			    return err;
			DASSERT( wia->gdata_part == item->index );

			wia->gdata_group = group;
			wia->gdata_used  = end_off - base_off;
		    }

		    if ( end_off > overlap2 )
			 end_off = overlap2;

		    noPRINT("> COLLECT PART DATA:"
			    " %llx .. %llx -> %llx + %llx, base = %9llx + %6x\n",
				overlap1, end_off,
				overlap1 - base_off, end_off - overlap1,
				base_off, wia->gdata_used );

		    // Without 'keep_zeros', 'gdata' is prefilled with empty
		    // sectors, which aren't zero, and sparse writing skips zeros.
		    // So a sector that is only written in parts must be cleared
		    // first.

		    const u32 goff1 = overlap1 - base_off;
		    const u32 goff2 = end_off  - base_off;
		    u32 sect;
		    for ( sect = goff1 / WII_SECTOR_SIZE;
			  !wia->keep_zeros && sect < wia->chunk_sectors
				&& sect * WII_SECTOR_SIZE < goff2; sect++ )
		    {
			if (!wia->gdata_written[sect])
			{
			    wia->gdata_written[sect] = 1;
			    const u32 soff = sect * WII_SECTOR_SIZE;
			    if ( goff1 > soff || goff2 < soff + WII_SECTOR_SIZE )
				memset(wia->gdata+soff,0,WII_SECTOR_SIZE);
			}
		    }

		    memcpy( wia->gdata + goff1,
			    (ccp)buf + (overlap1-off),
			    end_off - overlap1 );
		    overlap1 = end_off;
		}
	    }
	    break;

	  default:
	    if (!item->size)
		break;
	    PRINT("mode=%x, off=%llx, size=%llx\n",item->mode,item->offset,item->size);
	    return ERROR0(ERR_INTERNAL,0);
	}
      }
    }

    return ERR_OK;
}

///////////////////////////////////////////////////////////////////////////////

enumError WriteSparseWIA
(
    struct SuperFile_t	* sf,		// destination file
    off_t		off,		// file offset
    const void		* buf,		// source buffer
    size_t		count		// number of bytes to write
)
{
    return off + count < WII_PART_OFF
		? WriteWIA(sf,off,buf,count)
		: SparseHelper(sf,off,buf,count,WriteWIA,WIA_MIN_HOLE_SIZE);
}

///////////////////////////////////////////////////////////////////////////////

enumError WriteZeroWIA 
(
    struct SuperFile_t	* sf,		// destination file
    off_t		off,		// file offset
    size_t		count		// number of bytes to write
)
{
    ASSERT(sf);
    ASSERT(sf->wia);

    TRACE("#W# -----\n");
    TRACE(TRACE_RDWR_FORMAT, "#W# WriteZeroWIA()",
		GetFD(&sf->f), GetFP(&sf->f), (u64)off, (u64)off+count, count,
		off < sf->max_virt_off ? " <" : "" );
    TRACE(" - off = %llx,%llx,%llx\n",
		(u64)sf->f.file_off, (u64)sf->f.max_off,
		(u64)sf->max_virt_off);

    // [wia]
    return ERROR0(ERR_NOT_IMPLEMENTED,"WIA is not supported yet.\n");
}

///////////////////////////////////////////////////////////////////////////////

enumError FlushWIA
(
    struct SuperFile_t	* sf		// destination file
)
{
    ASSERT(sf);
    ASSERT(sf->wia);

    enumError err = ERR_OK;
    wia_controller_t * wia = sf->wia;
    if (wia->is_writing)
    {
	err = write_cached_gdata(sf,-1);
	if (!err)
	    err = FlushFile(sf);
    }

    return err;
}

//
///////////////////////////////////////////////////////////////////////////////
///////////////			setup write WIA			///////////////
///////////////////////////////////////////////////////////////////////////////

static wia_raw_data_t * need_raw_data
(
    wia_controller_t	* wia,		// valid pointer
    u32			grow_size,	// if field is full grow # elements
    u64			data_offset,	// offset of data
    u64			data_size,	// size of data
    u32			* return_n_sect	// not NULL && data_size>0: return n_sect
)
{
    DASSERT(wia);
    DASSERT( grow_size > 0 );
    if ( wia->raw_data_used == wia->raw_data_size )
    {
	wia->raw_data_size += grow_size;
	noPRINT("ALLOC %u RAW_DATA\n",wia->raw_data_size);
	wia->raw_data
	    = REALLOC( wia->raw_data, wia->raw_data_size * sizeof(*wia->raw_data) );
    }

    wia_raw_data_t * rdata = wia->raw_data + wia->raw_data_used++;
    memset(rdata,0,sizeof(*rdata));

    if (data_size)
    {
	const u32 sect1  = data_offset / WII_SECTOR_SIZE;
	const u32 sect2	 = ( data_offset + data_size + WII_SECTOR_SIZE - 1 ) / WII_SECTOR_SIZE;
	const u32 n_sect = sect2 - sect1;
	const u32 chunk_sectors = wia->file_chunk_size / WII_SECTOR_SIZE;
	const u32 n_grp  = ( n_sect + chunk_sectors - 1 ) / chunk_sectors;

	rdata->raw_data_off	= hton64(data_offset);
	rdata->raw_data_size	= hton64(data_size);
	rdata->group_index	= htonl(wia->group_used);
	rdata->n_groups		= htonl(n_grp);
	wia->group_used		+= n_grp;

	if (return_n_sect)
	    *return_n_sect = n_sect;
    }

    return rdata;
}

///////////////////////////////////////////////////////////////////////////////

static enumError FinishSetupWriteWIA
(
    struct SuperFile_t	* sf		// file to setup
)
{
    DASSERT(sf);
    DASSERT(sf->wia);
    
    wia_controller_t * wia = sf->wia;
    wia_disc_t * disc = &wia->disc;


    //----- setup raw data area

    wd_memmap_item_t * it;

    it = wd_insert_memmap(&wia->memmap,WIA_MM_HEADER_DATA,0,sizeof(disc->dhead));
    DASSERT(it);
    it->data = disc->dhead;
    snprintf(it->info,sizeof(it->info),"Disc header");

    it = wia->memmap.item + wia->memmap.used - 1;
    u64 fsize = it->offset + it->size;
    if ( fsize < wia->fhead.iso_file_size )
	 fsize = wia->fhead.iso_file_size;
    it = wd_insert_memmap(&wia->memmap,WIA_MM_EOF,fsize,0);
    DASSERT(it);
    snprintf(it->info,sizeof(it->info),"--- end of file ---");

    if ( fsize < WIA_MAX_SUPPORTED_ISO_SIZE )
    {
	it = wd_insert_memmap(&wia->memmap,WIA_MM_GROWING,fsize,
				WIA_MAX_SUPPORTED_ISO_SIZE-fsize);
	DASSERT(it);
	snprintf(it->info,sizeof(it->info),"additional space");
    }

    u64 last_off = 0;
    for(;;)
    {
	bool dirty = false;
	const wd_memmap_item_t * item = wia->memmap.item;
	const wd_memmap_item_t * item_end = item + wia->memmap.used;
	for ( ; item < item_end; item++ )
	{
	    if ( last_off < item->offset )
	    {
		u64 size = item->offset - last_off;
		if ( last_off < WII_PART_OFF )
		{
		    // small chunk to allow fast access to disc header
		    const u32 max_size = WII_PART_OFF - last_off;
		    if ( size > max_size )
			 size = max_size;
		}
		u32 n_sect = 0;
		wia_raw_data_t * rdata
		    = need_raw_data( wia, 0x20, last_off, size, &n_sect );

		it = wd_insert_memmap(&wia->memmap,WIA_MM_RAW_GDATA,last_off,size);
		DASSERT(it);
		it->index = wia->raw_data_used - 1;
		const u32 n_groups = ntohl(rdata->n_groups);
		snprintf(it->info,sizeof(it->info),
			    "RAW #%u, %u sector%s, %u chunk%s, %s",
			    it->index,
			    n_sect, n_sect == 1 ? "" : "s",
			    n_groups, n_groups == 1 ? "" : "s",
			    wd_print_size_1024(0,0,size,false) );

		dirty = true;
		break;
	    }
	    last_off = item->offset + item->size;
	}
	if (!dirty)
	    break;
    }
    wia->growing = need_raw_data(wia,1,0,0,0);
    wia->memory_usage += wia->raw_data_size * sizeof(*wia->raw_data);
    sf->progress_add_total += wia->raw_data_size * sizeof(*wia->raw_data);


    //----- setup group area

    if (wia->group_used)
    {
	wia->group_size = wia->group_used;
	PRINT("ALLOC %u GROUPS\n",wia->group_size);
	wia->group = CALLOC(wia->group_size,sizeof(*wia->group));
	wia->memory_usage += wia->group_size * sizeof(*wia->group);
	sf->progress_add_total += wia->group_size * sizeof(*wia->group);
    }


    //----- logging

    if ( verbose > 1 )
	printf("  Compression mode: %s (method %s, level %u, chunk size %s, mem ~%u MiB)\n",
		wd_print_compression(0,0,disc->compression,
				disc->compr_level,disc->chunk_size,2),
		wd_get_compression_name(disc->compression,"?"),
		disc->compr_level,
		wd_print_size_1024(0,0,disc->chunk_size,false),
		( wia->memory_usage + MiB/2 ) / MiB );

    if ( logging > 0 )
    {
	printf("\n%s memory map:\n\n", wia->is_rvz ? "RVZ" : "WIA" );
	wd_print_memmap(stdout,3,&wia->memmap);
	putchar('\n');
    }


    //----- finish setup

    wia->write_data_off	= sizeof(wia_file_head_t)
			+ sizeof(wia_disc_t)
			+ sizeof(wia_part_t) * disc->n_part;
    sf->progress_add_total += wia->write_data_off + sizeof(wia_part_t) * disc->n_part;

    wia->is_valid = true;
    const enumOFT oft = wia->is_rvz ? OFT_RVZ : OFT_WIA;
    SetupIOD(sf,oft,oft);

    //----- preallocate disc space

    if ( disc->compression >= WD_COMPR__FIRST_REAL )
    {
	if ( sf->src && !sf->raw_mode )
	{
	    wd_disc_t * disc = OpenDiscSF(sf->src,false,true);
	    if (disc)
		fsize = wd_count_used_disc_size(disc,1,0);
	}
	PreallocateF(&sf->f,0,fsize);
    }

    return ERR_OK;
}

///////////////////////////////////////////////////////////////////////////////

static void setup_dynamic_mem
(
    void			* param,	// user defined parameter
    struct wd_memmap_t		* mm,		// valid pointer to patch object
    struct wd_memmap_item_t	* item		// valid pointer to inserted item
)
{
    if ( item->mode == WIA_MM_CACHED_DATA )
    {
	PRINT("ALLOC PART HEADER #%u, size=%llx\n",item->index,item->size);
	item->data = CALLOC(1,item->size);
	item->data_alloced = true;

	wia_controller_t * wia = param;
	DASSERT(wia);
	item->index = wia->raw_data_used;

	// 'n_groups' is 1 for WIA; small RVZ chunks need more groups
	need_raw_data(wia,0x20,item->offset,item->size,0);
    }
}

///////////////////////////////////////////////////////////////////////////////

enumError SetupWriteWIA
(
    struct SuperFile_t	* sf,		// file to setup
    u64			src_file_size	// NULL or source file size
)
{
    ASSERT(sf);
    PRINT("#W# SetupWriteWIA(%p,%llx) src=%p, file=%d/%p, oft=%x, wia=%p, v=%s/%s\n",
		sf, src_file_size,
		sf->src, GetFD(&sf->f), GetFP(&sf->f),
		sf->iod.oft, sf->wia,
		PrintVersionWIA(0,0,WIA_VERSION_COMPATIBLE),
		PrintVersionWIA(0,0,WIA_VERSION) );

    if (sf->wia)
	return ERROR0(ERR_INTERNAL,0);

    sf->progress_trigger = sf->progress_trigger_init = 0;


    //----- setup controller

    wia_controller_t * wia = CALLOC(1,sizeof(*wia));
    sf->wia = wia;
    wia->is_writing = true;
    wia->is_rvz = sf->iod.oft == OFT_RVZ;
    wia->gdata_group = wia->gdata_part = -1;  // reset gdata

    // WIA: The chunk size is a multiple of 2 MiB.
    // RVZ: Also a power of 2 between 32 KiB and 1 MiB. The default is
    //      128 KiB like Dolphin, because small chunks are loaded faster.

    u32 chunk_size = opt_compr_chunk_size ? opt_compr_chunk_size : opt_chunk_size;
    if ( wia->is_rvz && chunk_size <= 1 )
	chunk_size = RVZ_DEF_CHUNK_SIZE;

    // Dolphin (seen with v2503) reads RVZ and WIA files with chunks larger
    // than 2 MiB wrong: Even its own files differ after a round trip. So
    // never write such a RVZ. 2 MiB is also the maximum that Dolphin offers.

    if ( wia->is_rvz && chunk_size > RVZ_MAX_CHUNK_SIZE )
	chunk_size = RVZ_MAX_CHUNK_SIZE;

    if ( wia->is_rvz && chunk_size < WIA_BASE_CHUNK_SIZE )
    {
	u32 pow2 = RVZ_MIN_CHUNK_SIZE;
	while ( 2*pow2 <= chunk_size )
	    pow2 *= 2;
	AllocBufferRVZ(wia,pow2);
    }
    else
	AllocBufferWIA(wia,chunk_size,true,false);


    //----- select compression method

    wd_compression_t compr_method = opt_compr_method;
    if (wia->is_rvz)
    {
     #ifdef HAVE_ZSTD
	if (!opt_compr_set)
	    compr_method = WD_COMPR_ZSTD;
     #endif
	if ( compr_method == WD_COMPR_PURGE )
	    return ERROR0(ERR_SEMANTIC,
		"RVZ doesn't support the compression method PURGE: %s\n",
		sf->f.fname );
    }
    else if ( compr_method == WD_COMPR_ZSTD )
	return ERROR0(ERR_SEMANTIC,
		"WIA doesn't support the compression method ZSTD,"
		" use RVZ (option --rvz) instead: %s\n",
		sf->f.fname );


    //----- setup file header

    wia_file_head_t *fhead = &wia->fhead;
    memcpy(fhead->magic, wia->is_rvz ? RVZ_MAGIC : WIA_MAGIC, sizeof(fhead->magic) );
    fhead->magic[3]++; // magic is invalid now
    fhead->version		= wia->is_rvz ? RVZ_VERSION : WIA_VERSION;
    fhead->version_compatible	= wia->is_rvz ? RVZ_VERSION_COMPATIBLE
					      : WIA_VERSION_COMPATIBLE;
    fhead->iso_file_size	= src_file_size ? src_file_size
					: sf->src ? sf->src->file_size : 0;

    //----- setup disc info && compression

    wia_disc_t *disc = &wia->disc;
    disc->disc_type	= WD_DT_UNKNOWN;
    disc->compression	= compr_method;
    disc->chunk_size	= wia->file_chunk_size;
    wia->keep_zeros	= wia->is_rvz || compr_method >= WD_COMPR__FIRST_REAL;

    switch(compr_method)
    {
	case WD_COMPR__N:
	case WD_COMPR_NONE:
	case WD_COMPR_PURGE:
	    // nothing to do
	    break;

	case WD_COMPR_ZSTD:
	 #ifndef HAVE_ZSTD
	    return ERROR0(ERR_NOT_IMPLEMENTED,
			"No ZSTD support for this build! Sorry!\n");
	 #else
	    disc->compr_level = opt_compr_level >= 1 && opt_compr_level <= 9
				? opt_compr_level : RVZ_DEF_ZSTD_LEVEL;
	    wia->memory_usage += 2 * wia->chunk_size; // only a rough estimation
	 #endif
	    break;

	case WD_COMPR_BZIP2:
	 #ifdef NO_BZIP2
	    return ERROR0(ERR_NOT_IMPLEMENTED,
			"No bzip2 support for this release! Sorry!\n");
	 #else
	    disc->compr_level = CalcCompressionLevelBZIP2(opt_compr_level);
	    wia->memory_usage += CalcMemoryUsageBZIP2(opt_compr_level,true);
	 #endif
	    PRINT("OPEN STREAM\n");
	    OpenStreamWFile(&sf->f);
	    break;

	case WD_COMPR_LZMA:
	    {
		EncLZMA_t lzma;
		enumError err = EncLZMA_Open(&lzma,sf->f.fname,opt_compr_level,false);
		if (err)
		    return err;
		disc->compr_level = lzma.compr_level;
		wia->memory_usage += CalcMemoryUsageLZMA(lzma.compr_level,true);
		const size_t len = lzma.enc_props_len < sizeof(disc->compr_data)
				 ? lzma.enc_props_len : sizeof(disc->compr_data);
		disc->compr_data_len = len;
		memcpy(disc->compr_data,lzma.enc_props,len);
		EncLZMA_Close(&lzma);
	    }
	    break;

	case WD_COMPR_LZMA2:
	    {
		EncLZMA_t lzma;
		enumError err = EncLZMA2_Open(&lzma,sf->f.fname,opt_compr_level,false);
		if (err)
		    return err;
		disc->compr_level = lzma.compr_level;
		const size_t len = lzma.enc_props_len < sizeof(disc->compr_data)
				 ? lzma.enc_props_len : sizeof(disc->compr_data);
		disc->compr_data_len = len;
		wia->memory_usage += CalcMemoryUsageLZMA2(lzma.compr_level,true);
		memcpy(disc->compr_data,lzma.enc_props,len);
		EncLZMA2_Close(&lzma);
	    }
	    break;
    }


    //----- check source disc type

    if (!sf->src)
	return FinishSetupWriteWIA(sf);

    wd_disc_t * wdisc = OpenDiscSF(sf->src,true,false);
    if (!wdisc)
	return FinishSetupWriteWIA(sf);
    wia->wdisc = wd_dup_disc(wdisc);
    sf->source_size = wd_count_used_disc_blocks(wdisc,1,0) * (u64)WII_SECTOR_SIZE;

    disc->disc_type = wdisc->disc_type;
    if ( disc->disc_type == WD_DT_GAMECUBE )
	return FinishSetupWriteWIA(sf);

    if (wdisc->have_overlays)
    {
	if ( verbose >= -1 )
	    ERROR0(ERR_WARNING,
		"Wii disc contains overlayed partitions!\n"
		"=> Create WIA in non effective raw mode: %s\n",
		sf->f.fname );
	return FinishSetupWriteWIA(sf);
    }


    int ip;
    for ( ip = 0; ip < wdisc->n_part; ip++ )
    {
	wd_part_t * wpart = wdisc->part + ip;
	wd_load_part(wpart,true,true,false);
	noPRINT("SETUP PARTITION #%u: %s\n",
		ip, wd_print_part_name(0,0,wpart->part_type,WD_PNAME_NUM_INFO) );
	if (!wpart->is_valid)
	{
	    if ( verbose >= -1 )
		ERROR0(ERR_WARNING,
			"Wii disc contains invalid partitions!\n"
			"=> Create WIA in non effective raw mode: %s\n",
			sf->f.fname );
	    return FinishSetupWriteWIA(sf);
	}
    }


    //----- setup wii partitions

    disc->n_part = wdisc->n_part;
    memcpy(&disc->dhead,&wdisc->dhead,sizeof(disc->dhead));

    wia_part_t * part = CALLOC(disc->n_part,sizeof(wia_part_t));
    wia->part = part;
    const u32 file_chunk_sectors = wia->file_chunk_size / WII_SECTOR_SIZE;

    for ( ip = 0; ip < wdisc->n_part; ip++, part++ )
    {
	wd_part_t * wpart	= wdisc->part + ip;
	memcpy(part->part_key,wpart->key,sizeof(part->part_key));

	wia_part_data_t * pd	= part->pd;
	pd->first_sector	= wpart->data_sector;
	if ( pd->first_sector < WII_PART_OFF / WII_SECTOR_SIZE )
	     pd->first_sector = WII_PART_OFF / WII_SECTOR_SIZE;
	pd->n_sectors		= wpart->end_mgr_sector - pd->first_sector;
	pd->n_groups		= ( pd->n_sectors + file_chunk_sectors - 1 )
				/ file_chunk_sectors;
	pd->group_index		= wia->group_used;
	wia->group_used		+= pd->n_groups;


	pd++;
	pd->first_sector	= wpart->end_mgr_sector;
	pd->n_sectors		= wpart->end_sector - pd->first_sector;
	pd->n_groups		= ( pd->n_sectors + file_chunk_sectors - 1 )
				/ file_chunk_sectors;
	pd->group_index		= wia->group_used;
	wia->group_used		+= pd->n_groups;

	noTRACE("PT %u, sect = %x,%x,%x\n",
		ip, pd->first_sector, pd->n_sectors, pd->n_groups );
    }

    wd_insert_memmap_disc_part(&wia->memmap,wdisc,setup_dynamic_mem,wia,
			WIA_MM_CACHED_DATA,
			WIA_MM_PART_GDATA_0, WIA_MM_PART_GDATA_1,
			WIA_MM_IGNORE, WIA_MM_IGNORE );


    //----- finish setup

    return FinishSetupWriteWIA(sf);
}

//
///////////////////////////////////////////////////////////////////////////////
///////////////			term write WIA			///////////////
///////////////////////////////////////////////////////////////////////////////

enumError TermWriteWIA 
(
    struct SuperFile_t	* sf		// file to terminate
)
{
    ASSERT(sf);
    ASSERT(sf->wia);
    PRINT("#W# TermWriteWIA(%p)\n",sf);

    sf->progress_trigger = sf->progress_trigger_init = 1;

    wia_controller_t * wia = sf->wia;
    wia_disc_t *disc = &wia->disc;


    //----- write chached gdata

    enumError err = write_cached_gdata(sf,-1);
    if (!err)
	err = write_unused_part_groups(sf);
    if (err)
	return err;


    //----- write cached data

    wd_memmap_item_t *it, *it_end = wia->memmap.item + wia->memmap.used;
    for ( it = wia->memmap.item; it < it_end; it++ )
	if ( it->mode == WIA_MM_CACHED_DATA )
	{
	    DASSERT( it->index < wia->raw_data_used );
	    wia_raw_data_t * rdata = wia->raw_data + it->index;
	    DASSERT( ntohl(rdata->group_index) < wia->group_used );
	    err = write_raw_data(sf,it->data,it->size,ntohl(rdata->group_index));
	    if (err)
		return err;
	}
    

    //----- write raw data table

    DASSERT( wia->raw_data_used > 0 );
    if (!wia->growing->n_groups)
	wia->raw_data_used--;

    if (wia->raw_data_used)
    {
	DASSERT(wia->raw_data);
	disc->n_raw_data	= wia->raw_data_used;
	disc->raw_data_off	= wia->write_data_off;
	const u32 raw_data_len	= wia->raw_data_used * sizeof(wia_raw_data_t);
	err = write_data( sf, 0, wia->raw_data, raw_data_len, -1, &disc->raw_data_size );
	PRINT("** RAW DATA TABLE: n=%d, off=%llx, size=%x\n",
			disc->n_raw_data, disc->raw_data_off, disc->raw_data_size );
	if (err)
	    return err;
    }


    //----- write group table

    if (wia->group_used)
    {
	DASSERT(wia->group);
	disc->n_groups	= wia->group_used;
	disc->group_off	= wia->write_data_off;
	if (wia->is_rvz)
	{
	    // RVZ packing isn't used => 'rvz_packed_size' is always 0

	    const u32 rvz_len = wia->group_used * sizeof(rvz_group_t);
	    rvz_group_t * rvz_group = CALLOC(1,rvz_len);
	    u32 i;
	    for ( i = 0; i < wia->group_used; i++ )
	    {
		rvz_group[i].data_off4 = wia->group[i].data_off4;
		rvz_group[i].data_size = wia->group[i].data_size;
	    }
	    err = write_data( sf, 0, rvz_group, rvz_len, -1, &disc->group_size );
	    FREE(rvz_group);
	}
	else
	{
	    const u32 group_len = wia->group_used * sizeof(wia_group_t);
	    err = write_data( sf, 0, wia->group, group_len, -1, &disc->group_size );
	}
	PRINT("** GROUP TABLE: n=%d, off=%llx, size=%x\n",
			disc->n_groups, disc->group_off, disc->group_size );
	if (err)
	    return err;
    }


    //----- calc part header

    int ip;
    for ( ip = 0; ip < disc->n_part; ip++ )
	wia_hton_part(wia->part+ip,0);

    const u32 total_part_size = sizeof(wia_part_t) * disc->n_part;
    const u64 part_off = sizeof(wia_file_head_t) + sizeof(wia_disc_t);


    //----- calc disc info

    disc->part_t_size		= sizeof(wia_part_t);
    disc->part_off		= part_off;
    SHA1((u8*)wia->part,total_part_size,disc->part_hash);

    wia_hton_disc(disc,disc);


    //----- calc file header

    wia_file_head_t *fhead	= &wia->fhead;
    memcpy(fhead->magic, wia->is_rvz ? RVZ_MAGIC : WIA_MAGIC, sizeof(fhead->magic) );
    fhead->version		= wia->is_rvz ? RVZ_VERSION : WIA_VERSION;
    fhead->version_compatible	= wia->is_rvz ? RVZ_VERSION_COMPATIBLE
					      : WIA_VERSION_COMPATIBLE;
    fhead->disc_size		= sizeof(wia_disc_t);
    fhead->wia_file_size	= sf->f.max_off;

    SHA1((u8*)disc,sizeof(*disc),fhead->disc_hash);
    wia_hton_file_head(fhead,fhead);

    SHA1((u8*)fhead, sizeof(*fhead)-sizeof(fhead->file_head_hash),
		fhead->file_head_hash );


    //----- write data

    err = WriteAtF(&sf->f,0,fhead,sizeof(*fhead));
    if (err)
	return err;

    WriteAtF(&sf->f,sizeof(*fhead),disc,sizeof(*disc));
    if (err)
	return err;

    WriteAtF(&sf->f,part_off,wia->part,total_part_size);
    if (err)
	return err;


    // convert back to local endian

    wia_ntoh_file_head(fhead,fhead);
    wia_ntoh_disc(disc,disc);
    for ( ip = 0; ip < disc->n_part; ip++ )
	wia_ntoh_part(wia->part+ip,0);

    return ERR_OK;
}

//
///////////////////////////////////////////////////////////////////////////////
///////////////			endian conversions		///////////////
///////////////////////////////////////////////////////////////////////////////

void wia_ntoh_file_head ( wia_file_head_t * dest, const wia_file_head_t * src )
{
    DASSERT(dest);

    if (!src)
	src = dest;
    else if ( dest != src )
	memcpy(dest,src,sizeof(*dest));

    dest->version		= ntohl (src->version);
    dest->version_compatible	= ntohl (src->version_compatible);

    dest->disc_size		= ntohl (src->disc_size);

    dest->iso_file_size		= ntoh64(src->iso_file_size);
    dest->wia_file_size		= ntoh64(src->wia_file_size);
}

///////////////////////////////////////////////////////////////////////////////

void wia_hton_file_head ( wia_file_head_t * dest, const wia_file_head_t * src )
{
    DASSERT(dest);

    if (!src)
	src = dest;
    else if ( dest != src )
	memcpy(dest,src,sizeof(*dest));

    dest->version		= htonl (src->version);
    dest->version_compatible	= htonl (src->version_compatible);

    dest->disc_size		= htonl (src->disc_size);

    dest->iso_file_size		= hton64(src->iso_file_size);
    dest->wia_file_size		= hton64(src->wia_file_size);
}

///////////////////////////////////////////////////////////////////////////////
///////////////////////////////////////////////////////////////////////////////

void wia_ntoh_disc ( wia_disc_t * dest, const wia_disc_t * src )
{
    DASSERT(dest);

    if (!src)
	src = dest;
    else if ( dest != src )
	memcpy(dest,src,sizeof(*dest));

    dest->disc_type		= ntohl (src->disc_type);
    dest->compression		= ntohl (src->compression);
    dest->compr_level		= ntohl (src->compr_level);
    dest->chunk_size		= ntohl (src->chunk_size);

    dest->n_part		= ntohl (src->n_part);
    dest->part_t_size		= ntohl (src->part_t_size);
    dest->part_off		= ntoh64(src->part_off);

    dest->n_raw_data		= ntohl (src->n_raw_data);
    dest->raw_data_off		= ntoh64(src->raw_data_off);
    dest->raw_data_size		= ntohl (src->raw_data_size);

    dest->n_groups		= ntohl (src->n_groups);
    dest->group_off		= ntoh64(src->group_off);
    dest->group_size		= ntohl (src->group_size);
}

///////////////////////////////////////////////////////////////////////////////

void wia_hton_disc ( wia_disc_t * dest, const wia_disc_t * src )
{
    DASSERT(dest);

    if (!src)
	src = dest;
    else if ( dest != src )
	memcpy(dest,src,sizeof(*dest));

    dest->disc_type		= htonl (src->disc_type);
    dest->compression		= htonl (src->compression);
    dest->compr_level		= htonl (src->compr_level);
    dest->chunk_size		= htonl (src->chunk_size);

    dest->n_part		= htonl (src->n_part);
    dest->part_t_size		= htonl (src->part_t_size);
    dest->part_off		= hton64(src->part_off);

    dest->n_raw_data		= htonl (src->n_raw_data);
    dest->raw_data_off		= hton64(src->raw_data_off);
    dest->raw_data_size		= htonl (src->raw_data_size);

    dest->n_groups		= htonl (src->n_groups);
    dest->group_off		= hton64(src->group_off);
    dest->group_size		= htonl (src->group_size);
}

///////////////////////////////////////////////////////////////////////////////
///////////////////////////////////////////////////////////////////////////////

void wia_ntoh_part ( wia_part_t * dest, const wia_part_t * src )
{
    DASSERT(dest);

    if (!src)
	src = dest;
    else if ( dest != src )
	memcpy(dest,src,sizeof(*dest));

    int id;
    const wia_part_data_t * src_pd = src->pd;
    wia_part_data_t * dest_pd = dest->pd;

    for ( id = 0; id < sizeof(src->pd)/sizeof(src->pd[0]); id++, src_pd++, dest_pd++ )
    {
	dest_pd->first_sector	= ntohl (src_pd->first_sector);
	dest_pd->n_sectors	= ntohl (src_pd->n_sectors);

	dest_pd->group_index	= ntohl (src_pd->group_index);
	dest_pd->n_groups	= ntohl (src_pd->n_groups);
    }
}

///////////////////////////////////////////////////////////////////////////////

void wia_hton_part ( wia_part_t * dest, const wia_part_t * src )
{
    DASSERT(dest);

    if (!src)
	src = dest;
    else if ( dest != src )
	memcpy(dest,src,sizeof(*dest));

    int id;
    const wia_part_data_t * src_pd = src->pd;
    wia_part_data_t * dest_pd = dest->pd;

    for ( id = 0; id < sizeof(src->pd)/sizeof(src->pd[0]); id++, src_pd++, dest_pd++ )
    {
	dest_pd->first_sector	= htonl (src_pd->first_sector);
	dest_pd->n_sectors	= htonl (src_pd->n_sectors);

	dest_pd->group_index	= htonl (src_pd->group_index);
	dest_pd->n_groups	= htonl (src_pd->n_groups);
    }
}

///////////////////////////////////////////////////////////////////////////////
///////////////////////////////////////////////////////////////////////////////

void wia_ntoh_raw_data ( wia_raw_data_t * dest, const wia_raw_data_t * src )
{
    DASSERT(dest);

    if (!src)
	src = dest;
    else if ( dest != src )
	memcpy(dest,src,sizeof(*dest));

    dest->raw_data_off		= ntoh64(src->raw_data_off);
    dest->raw_data_size		= ntoh64(src->raw_data_size);

    dest->group_index		= ntohl (src->group_index);
    dest->n_groups		= ntohl (src->n_groups);
}

///////////////////////////////////////////////////////////////////////////////

void wia_hton_raw_data ( wia_raw_data_t * dest, const wia_raw_data_t * src )
{
    DASSERT(dest);

    if (!src)
	src = dest;
    else if ( dest != src )
	memcpy(dest,src,sizeof(*dest));

    dest->raw_data_off		= hton64(src->raw_data_off);
    dest->raw_data_size		= hton64(src->raw_data_size);

    dest->group_index		= htonl (src->group_index);
    dest->n_groups		= htonl (src->n_groups);
}

//
///////////////////////////////////////////////////////////////////////////////
///////////////			    E N D			///////////////
///////////////////////////////////////////////////////////////////////////////

