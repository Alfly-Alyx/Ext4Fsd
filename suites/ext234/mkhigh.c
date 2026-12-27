/* mkhigh img dir... : adds in each dir a fragmented file "hfrag" and a plain file "hplain" beyond block 2^32 */
#include <ext2fs/ext2fs.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define CK(x) do{errcode_t e=(x);if(e){printf("%d: %s\n",__LINE__,error_message(e));exit(1);}}while(0)
static blk64_t nxt=0x100000000ull+5000000;
static errcode_t ab(ext2_filsys fs,blk64_t g,blk64_t*r){while(ext2fs_test_block_bitmap2(fs->block_map,nxt))nxt++;*r=nxt++;return 0;}
int main(int c,char**v){initialize_ext2_error_table();ext2_filsys fs;CK(ext2fs_open(v[1],EXT2_FLAG_RW|EXT2_FLAG_64BITS,0,0,unix_io_manager,&fs));CK(ext2fs_read_bitmaps(fs));ext2fs_set_alloc_block_callback(fs,ab,0);
 for(int a=2;a<c;a++)for(int k=0;k<2;k++){ext2_ino_t d,i;struct ext2_inode in={0};ext2_file_t f;char buf[4096];unsigned w;int n=k?700:1000;
  CK(ext2fs_namei(fs,2,2,v[a],&d));CK(ext2fs_new_inode(fs,d,0100644,0,&i));in.i_mode=0100644;in.i_links_count=1;in.i_flags=EXT4_EXTENTS_FL;CK(ext2fs_write_new_inode(fs,i,&in));ext2fs_inode_alloc_stats2(fs,i,1,0);
  errcode_t e=ext2fs_link(fs,d,k?"hplain":"hfrag",i,EXT2_FT_REG_FILE);CK(e);
  CK(ext2fs_file_open(fs,i,EXT2_FILE_WRITE,&f));for(int b=0;b<n;b++){memset(buf,b,4096);sprintf(buf,"%s %d %d",v[a],k,b);CK(ext2fs_file_llseek(f,(k?1ll:2ll)*b*4096,0,0));CK(ext2fs_file_write(f,buf,4096,&w));}CK(ext2fs_file_close(f));}
 CK(ext2fs_close_free(&fs));puts("ok");return 0;}
