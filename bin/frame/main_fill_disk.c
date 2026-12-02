/*
 * Copyright (c) 2016,2017 Qualcomm Technologies, Inc.  All Rights Reserved.
 * Qualcomm Proprietary and Confidential.
 *
 */

/*===========================================================================

                        EDIT HISTORY FOR MODULE

  This section contains comments describing changes made to the module.
  Notice that changes are listed in reverse chronological order.

  $Header: $
  $DateTime: $
  $Author: $

when         who   what, where, why
----------   ---   ---------------------------------------------------------
2017-03-02   wek   Use open/read/write calls instead of fopen stream APIs
2016-06-27   wek   Fill the file system with random data.

===========================================================================*/

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <malloc.h>

#ifndef __ANDROID__
  #include <sys/statvfs.h>
#else
  #include <sys/vfs.h>
  #define statvfs statfs
#endif

#include <sys/vfs.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include "fv_log.h"
#include "fv_tests.h"
#include "fv_frame.h"

/* Linear Congruential Generator for Random Numbers. */
uint64_t fast_rand64(uint64_t *seed)
{
  uint64_t val = *seed;
  val = (3935559000370003845LL * val + 3037000493LL);
  *seed = val;
  return val;
}


#define SIZE_4MB     (4 * 1024 * 1024)
#define SEED_VAL 0x074a60277488409d

#define PATTERN_SIZE  SIZE_4MB

uint64_t seed = SEED_VAL;

void fill_pattern(char *pattern, size_t pattern_size)
{
  size_t i;
  size_t size = pattern_size/sizeof(uint64_t);
  uint64_t val;
  uint64_t *buffer = (uint64_t *)pattern;

  for (i = 0; i < size; i++)
  {
    val = fast_rand64(&seed);
    buffer[i] = val;
  }
}


/* Tries to drop the page cache in linux. */
void drop_cache (void)
{
  int fd;
  int result = 1;

  fd = open ("/proc/sys/vm/drop_caches", O_WRONLY);
  if (fd < 0)
  {
    printf ("Failed to open the file to drop the page cache %d", errno);
    return;
  }

  result = write (fd, "3", 1);
  if (result <= 0)
    printf ("Failed to write to drop the page cache %d %d", result, errno);

  result = close (fd);
  if (result != 0)
    printf ("Failed to close page cache file %d %d", result, errno);
}

/* Try to open a file. */
static int open_file_check (const char *filename)
{
  int fd;
  int ret;

  /* No need to open with O_SYNC because we will sync at the end of every
     write benchmark, no need to sync on every write call.
     The O_DIRECT flag will help on reducing the caching effects of the OS
     during reads and writes. */
  fd = open(filename, (O_CREAT | O_DIRECT | O_RDWR), 0666);
  if (fd < 0) {
    ret = errno;
    if (ret == EINVAL) {
      /* Try opening without O_DIRECT */
      printf ("start_tests: retry opening '%s' without O_DIRECT", filename);
      /* Don't open with O_DIRECT, but do add O_SYNC. O_DIRECT reduces the
         effect of the OS caching during writes. If we don't have O_DIRECT
         support, then we should flush on every write call to reduce
         the OS caching effects and not get inflated benchmark results. */
      fd = open(filename, (O_CREAT | O_SYNC | O_RDWR), 0666);
      if (fd < 0) {
        printf ("start_tests: can't open any file descriptor for '%s'", filename);
      }
    } else {
      printf("start_tests: error %d opening file descriptor for '%s'", ret, filename);
    }
  }
  return fd;
}

int main (int argc, char *argv[])
{
  int fd;
  off64_t file_size = 0;
  ssize_t res;
  int result = -1;
  off64_t fill_size;
  ssize_t size;
  off64_t offset = 0;
  off64_t res_off;
  char *pattern = NULL;
  char *verify = NULL;

  if (argc <= 2)
  {
    printf ("not enough arguments, call using %s path_to_file MB_to_fill\n", argv[0]);
    printf ("path_to_file   path to the file to use.\n");
    printf ("Mb_to_fill     Number of Megabytes to write. Write until error if"
            "set to 0\n");
    return -1;
  }

  fill_size = atoi(argv[2]);
  if (fill_size <= 0)
  {
    fill_size = 0;
    printf ("Application will fill the disk\n");
  }
  else
  {
    printf ("Application will write %lld MB to disk\n", (long long int)fill_size);
    fill_size *= 1024*1024;
  }

  printf ("Application will Start write at offset %lld MB\n", (long long int) offset/(1024*1024));

  pattern = memalign(ALIGNMENT_SIZE, PATTERN_SIZE);
  verify = memalign(ALIGNMENT_SIZE, PATTERN_SIZE);
  if (pattern == NULL || verify == NULL)
  {
    printf("failed to allocate memory\n");
    return -1;
  }

  fd = open_file_check(argv[1]);
  if (fd < 0)
  {
    printf ("Failed to open file %s\n", argv[1]);
    goto cleanup;
  }

  res_off = lseek64 (fd, offset, SEEK_SET);
  if(res_off != offset)
  {
    char errno_str[128];
    errno_str[0] = 0;
    strerror_r (errno, errno_str, 128);
    printf("failed to set write offset %d %s\n", errno, errno_str);
  }

  file_size = 0;
  seed = SEED_VAL;
  while (1)
  {
    size = PATTERN_SIZE;
    if (fill_size > 0)
    {
      /* Filled to given size. */
      if (file_size >= fill_size)
        break;
      if (fill_size - file_size < (off64_t)size)
        size = fill_size - file_size;
    }

    fill_pattern(pattern, PATTERN_SIZE);
    res = write(fd, pattern, size);
    if(res < 0)
    {
      char errno_str[128];

      if (errno == ENOSPC)
      {
        printf("File system full\n");
        break;
      }

      errno_str[0] = 0;
      strerror_r (errno, errno_str, 128);
      printf("failed to write %d %s\n", errno, errno_str);
      goto cleanup;
    }
    file_size += res;
  }

  /* Ok, filled the file system, now let's check the file data for integrity
   * just to be extra sure. */
  res_off = lseek64 (fd, offset, SEEK_SET);
  if(res_off != offset)
  {
    char errno_str[128];
    errno_str[0] = 0;
    strerror_r (errno, errno_str, 128);
    printf("failed to set read offset %d %s\n", errno, errno_str);
  }

  drop_cache();

  file_size = 0;
  seed = SEED_VAL;
  do{
    size = PATTERN_SIZE;

    if (fill_size - file_size < (off64_t)size)
      size = fill_size - file_size;

    fill_pattern(pattern, PATTERN_SIZE);
    res = read(fd, verify, size);
    if(res != size && memcmp(pattern, verify, res) != 0)
    {
      ssize_t i;
      int count = 0, limit = 10;
      if (read < 0)
      {
        char errno_str[128];
        errno_str[0] = 0;
        strerror_r (errno, errno_str, 128);
        printf("failed to read %d %s\n", errno, errno_str);
      }
      for (i = 0; i < res; i++)
      {
        if (pattern[i] != verify[i])
        {
          printf("Original 0x%x ReadBack 0x%x index %lld\n", pattern[i], verify[i], (long long int)i);
          count++;
        }
        if (count > limit)
        {
          printf("More than %d differences", limit);
          break;
        }
      }

      printf ("Read back failed to match\n");
      goto cleanup;
    }

    file_size += res;

  } while (file_size < fill_size);

  result = 0;

cleanup:
  close(fd);

  free(pattern);
  free(verify);

  if (result == 0)
    printf("RESULT:PASS\n");
  else
    printf("RESULT:FAIL\n");

  return result;
}


