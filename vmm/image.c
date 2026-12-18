// SPDX-License-Identifier: GPL-2.0-only
/* Import standalone QCOW2 into a linear v3 image. All mappings are private
 * and immutable. Sparse allocation and discard happen in the host filesystem. */
#include <dirent.h>
#include <endian.h>
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#include <zlib.h>
#include "image.h"
#include "../abi/hosted-uapi.h"
#include <ext2fs/ext2fs.h>
#include <sys/mman.h>

#define C 65536ULL
#define COPY (1ULL << 63)
#define MAGIC 0x514649fb
#define LIMIT (128ULL << 30)
#define DIRNAME "../disks/"
#define SELECTED DIRNAME ".selected"
static uint64_t ceildiv(uint64_t n, uint64_t d) { return (n+d-1)/d; }
static uint32_t get32(const void *p) { uint32_t v; memcpy(&v,p,4); return be32toh(v); }
static uint64_t get64(const void *p) { uint64_t v; memcpy(&v,p,8); return be64toh(v); }
static void put32(void *p, uint32_t v) { v=htobe32(v); memcpy(p,&v,4); }
static void put64(void *p, uint64_t v) { v=htobe64(v); memcpy(p,&v,8); }

static int io(int fd, void *buf, size_t len, uint64_t off, bool write)
{
	while (len) {
		ssize_t n = write ? pwrite(fd,buf,len,off) : pread(fd,buf,len,off);
		if (n < 0 && errno == EINTR) continue;
		if (n <= 0) { if (!n) errno=EIO; return -1; }
		buf=(char *)buf+n;
		off+=n;
		len-=n;
	}
	return 0;
}

/* Header, L1, refcount table, refcount blocks, L2 tables, guest data. */
static int layout(int fd, uint64_t size, uint64_t *base, bool create)
{
	if (!size || size>LIMIT || size%512) return -1;
	uint64_t clusters=ceildiv(size,C), l2=ceildiv(clusters,C/8);
	uint64_t refs=ceildiv(3+l2+clusters,C/2-1), first=3+refs+l2;
	*base=first*C;
	if (create && ftruncate(fd,*base+size)) return -1;
	unsigned char block[C], actual[C];
	for (uint64_t i=0;i<first;i++) {
		memset(block,0,C);
		if (!i) {
			put32(block,MAGIC); put32(block+4,3); put32(block+20,16);
			put64(block+24,size); put32(block+36,l2); put64(block+40,C);
			put64(block+48,2*C); put32(block+56,1);
			put32(block+96,4); put32(block+100,104);
		} else if (i==1) {
			for (uint64_t j=0;j<l2;j++) put64(block+8*j,COPY | ((3+refs+j)*C));
		} else if (i==2) {
			for (uint64_t j=0;j<refs;j++) put64(block+8*j,(3+j)*C);
		} else if (i<3+refs) {
			for (uint64_t j=0;j<C/2 && (i-3)*C/2+j<first+clusters;j++)
				block[2*j+1]=1;
		} else {
			uint64_t start=(i-3-refs)*(C/8);
			for (uint64_t j=0;j<C/8 && start+j<clusters;j++)
				put64(block+8*j,COPY | ((first+start+j)*C));
		}
		if (create) {
			if (io(fd,block,C,i*C,true)) return -1;
		} else if (io(fd,actual,C,i*C,false) || memcmp(actual,block,C)) return -1;
	}
	return 0;
}

/* Validate the unique ext4 candidate. Export the entire disk for p1 roots.
 * Preserve the legacy slice for other layouts until init can identify them. */
static uint64_t le64(const void *p) { uint64_t n; memcpy(&n,p,8); return le64toh(n); }
static uint32_t le32(const void *p) { uint32_t n; memcpy(&n,p,4); return le32toh(n); }

static int partition(int fd, uint64_t *bytes, uint64_t *base, bool export_disk, bool boot)
{
	/* Discoverable Partitions Specification XBOOTLDR, GPT byte order. */
	static const unsigned char xboot[16] = {
		0xff,0xc2,0x13,0xbc,0xe6,0x59,0x62,0x42,0xa3,0x52,0xb2,0x75,0xfd,0x6f,0x71,0x72
	};
	static const unsigned char linux_fs[16] = {
		0xaf,0x3d,0xc6,0x0f,0x83,0x84,0x72,0x47,0x8e,0x79,0x3d,0x69,0xd8,0x47,0x7d,0xe4
	};
	unsigned char hdr[512], entries[128*128];
	if (*bytes<1024 || io(fd,hdr,512,*base+512,false)) return -1;
	if (memcmp(hdr,"EFI PART",8)) return 0;
	uint32_t len=le32(hdr+12), crc=le32(hdr+16), count=le32(hdr+80);
	memset(hdr+16,0,4);
	if (len<92 || len>512 || crc32(0,hdr,len)!=crc || le64(hdr+24)!=1 ||
	    le64(hdr+72)!=2 || !count || count>128 || le32(hdr+84)!=128 ||
	    io(fd,entries,count*128,*base+1024,false) ||
	    crc32(0,entries,count*128)!=le32(hdr+88)) return -1;
	uint64_t start=0, end=0;
	for (unsigned i=0;i<count;i++) {
		unsigned char *entry=entries+128*i;
		if (memcmp(entry,boot ? xboot : linux_fs,16)) continue;
		if (start) return -1;
		start=le64(entry+32);
		end=le64(entry+40);
		if (start<34 || start<le64(hdr+40) || end>le64(hdr+48) ||
		    start>end || end>=*bytes/512-33) return -1;
	}
	if (!start) return boot ? 0 : -1;
	if (export_disk && !memcmp(entries,linux_fs,16)) return 0;
	*base+=start*512;
	*bytes=(end-start+1)*512;
	return 0;
}

/* A compressed L2 descriptor counts sectors including the leading offset.
 * The final sector can contain the beginning of the next stream. */
static int inflate_cluster(int src, int dst, uint64_t desc, unsigned bits,
			   uint64_t where, uint64_t remaining)
{
	unsigned shift=62-(bits-8);
	uint64_t offset=desc&((1ULL<<shift)-1);
	size_t len=(((desc&~(1ULL<<62))>>shift)+1)*512-(offset&511);
	size_t cluster=1U<<bits;
	unsigned char *buf=malloc(len+cluster);
	if (!buf) return -1;
	z_stream z={.next_in=buf,.avail_in=len,.next_out=buf+len,.avail_out=cluster};
	int rc=-1;
	if (!io(src,buf,len,offset,false) && inflateInit2(&z,-12)==Z_OK) {
		int result=inflate(&z,Z_FINISH);
		if (result==Z_STREAM_END && z.total_out==cluster)
			rc=io(dst,buf+len,remaining<cluster ? remaining : cluster,where,true);
		inflateEnd(&z);
	}
	free(buf);
	return rc;
}

static int image_view(int fd, uint64_t *bytes, uint64_t *base, bool export_disk)
{
	unsigned char h[32];
	*base=0;
	if (*bytes<4) return 0;
	if (io(fd,h,4,0,false)) return -1;
	if (get32(h)!=MAGIC) return 0;
	if (io(fd,h,sizeof(h),0,false)) return -1;
	uint64_t size=get64(h+24);
	if (layout(fd,size,base,false) || *bytes!=size+*base) {
		fprintf(stderr,"Invalid or non-linear QCOW2. Import with hosted disk import first.\n");
		errno=EINVAL;
		return -1;
	}
	*bytes=size;
	return partition(fd,bytes,base,export_disk,false);
}

int image_offset(int fd, uint64_t *bytes, uint64_t *base)
{
	return image_view(fd,bytes,base,true);
}

static int extract(int src,int dst,uint64_t length)
{
	unsigned char h[104], entry[8], buf[C];
	static const unsigned char zeros[C];
	uint64_t size=length, base=0, cluster=C, l1=0, table=0;
	if (io(src,h,sizeof(h),0,false)) return -1;
	bool qc=get32(h)==MAGIC;
	if (qc) {
		uint32_t version=get32(h+4), bits=get32(h+20);
		size=get64(h+24);
		if ((version!=2 && version!=3) || bits<9 || bits>21 || get64(h+8) ||
		    get32(h+16) || get32(h+32) || get32(h+60) ||
		    (version==3 && (get64(h+72) || get32(h+100)<104))) return -1;
		cluster=1ULL<<bits;
		l1=get64(h+40);
		if (!l1 || l1%cluster || l1>=length || !size || size>LIMIT ||
		    ceildiv(size,cluster*cluster/8)>get32(h+36) || layout(dst,size,&base,true)) return -1;
	} else if (!size || size>LIMIT || size%512 || ftruncate(dst,size)) return -1;
	for (uint64_t off=0;off<size;off+=cluster) {
		uint64_t pos=off;
		if (qc) {
			uint64_t index=off/cluster, slot=index%(cluster/8);
			if (!slot) {
				if (io(src,entry,8,l1+index/(cluster/8)*8,false)) return -1;
				table=get64(entry)&~COPY;
				if (table%cluster || table>length || (table && length-table<cluster)) return -1;
			}
			if (!table) continue;
			if (io(src,entry,8,table+slot*8,false)) return -1;
			pos=get64(entry)&~COPY;
			if (pos&(1ULL<<62)) {
				if (inflate_cluster(src,dst,pos,get32(h+20),base+off,size-off)) return -1;
				continue;
			}
			if (!pos || (pos&1)) continue;
			if (pos%cluster || pos>=length) return -1;
		}
		for (uint64_t j=0;j<cluster && off+j<size;j+=C) {
			size_t n=cluster<C ? cluster : C;
			if (n>size-off-j) n=size-off-j;
			if (io(src,buf,n,pos+j,false) ||
			    (memcmp(buf,zeros,n) && io(dst,buf,n,base+off+j,true))) return -1;
		}
	}
	if (qc && partition(dst,&size,&base,false,false)) return -1;
	if (size<2048 || io(dst,buf,2,base+1080,false) || buf[0]!=0x53 || buf[1]!=0xef)
		return -1;
	return 0;
}

static bool valid(const char *name)
{
	return *name && *name!='.' && strlen(name)<=64 &&
		!name[strspn(name,"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-")];
}
int selected_disk(char path[128])
{
	char name[66]={0};
	int fd=open(SELECTED,O_RDONLY|O_NOFOLLOW);
	if (fd<0) return errno==ENOENT ? 0 : -1;
	ssize_t n=read(fd,name,65);
	close(fd);
	if (n<=0 || !valid(name)) return -1;
	snprintf(path,128,DIRNAME "%s",name);
	return 1;
}

static int import_disk(const char *src,const char *path)
{
	struct stat st, after;
	char temp[]=DIRNAME ".import-XXXXXX";
	int in=open(src,O_RDONLY|O_NONBLOCK|O_NOFOLLOW), out=-1, rc=1;
	if (in<0 || fstat(in,&st) || !S_ISREG(st.st_mode) || flock(in,LOCK_SH|LOCK_NB)) goto done;
	if ((out=mkstemp(temp))<0) goto done;
	if (extract(in,out,st.st_size) || fsync(out) || fstat(in,&after) ||
	    after.st_size!=st.st_size || after.st_mtim.tv_sec!=st.st_mtim.tv_sec ||
	    after.st_mtim.tv_nsec!=st.st_mtim.tv_nsec) {
		fprintf(stderr,"导入失败，请检查空间及源盘。仅支持整盘 ext4 或独立的 QCOW2 v2/v3 ext4。\n");
		goto done;
	}
	if (link(temp,path)) goto done;
	rc=0;
	puts("已导入，原文件保留。请选为启动盘。");
done:
	if (rc && errno) perror("import");
	if (in>=0) close(in);
	if (out>=0) { close(out); unlink(temp); }
	return rc;
}

static int command(int argc,char **argv)
{
	char current[128]="", path[128];
	int selected=selected_disk(current);
	if (selected<0) return 1;
	if (argc==1 && !strcmp(argv[0],"list")) {
		DIR *d=opendir(DIRNAME);
		if (!d) return 1;
		struct dirent *e;
		puts("* 当前终端启动盘   容量 / 实占");
		if (!selected) puts("* 默认盘");
		while ((e=readdir(d))) {
			struct stat st;
			if (!valid(e->d_name) || fstatat(dirfd(d),e->d_name,&st,AT_SYMLINK_NOFOLLOW) ||
			    !S_ISREG(st.st_mode)) continue;
			unsigned char h[32];
			int fd=openat(dirfd(d),e->d_name,O_RDONLY|O_NOFOLLOW);
			if (fd<0) continue;
			bool qc=!io(fd,h,32,0,false) && get32(h)==MAGIC;
			close(fd);
			printf("%c %s  %s  %.1f / %.1f MiB\n",selected && !strcmp(current+strlen(DIRNAME),e->d_name)?'*':' ',
			       e->d_name,qc?"QCOW2":"raw", (qc?get64(h+24):(uint64_t)st.st_size)/1048576.,st.st_blocks/2048.);
		}
		closedir(d);
		return 0;
	}
	if (argc==1 && !strcmp(argv[0],"default")) return selected && unlink(SELECTED);
	if (argc<2 || !valid(argv[1])) return 1;
	snprintf(path,sizeof(path),DIRNAME "%s",argv[1]);
	if (argc==3 && !strcmp(argv[0],"import")) {
		if (!access(path,F_OK)) { puts("同名磁盘已存在"); return 1; }
		return import_disk(argv[2],path);
	}
	struct stat st;
	if (lstat(path,&st) || !S_ISREG(st.st_mode)) return 1;
	if (argc==2 && !strcmp(argv[0],"use")) {
		uint64_t bytes=st.st_size, base;
		int image=open(path,O_RDONLY|O_NOFOLLOW);
		if (image<0) return 1;
		unsigned char magic[2];
		int invalid=image_view(image,&bytes,&base,false) || bytes<2048 ||
			io(image,magic,2,base+1080,false) || magic[0]!=0x53 || magic[1]!=0xef;
		close(image);
		if (invalid) return 1;
		char temp[]=DIRNAME ".select-XXXXXX";
		int fd=mkstemp(temp);
		if (fd<0) return 1;
		int rc=io(fd,argv[1],strlen(argv[1]),0,true) || fsync(fd);
		close(fd);
		if (!rc && !rename(temp,SELECTED)) return 0;
		unlink(temp);
	}
	if (argc==3 && !strcmp(argv[0],"delete") && !strcmp(argv[2],"confirm") && strcmp(current,path)) {
		int fd=open(path,O_RDONLY|O_NOFOLLOW);
		if (fd<0) return 1;
		int rc=flock(fd,LOCK_EX|LOCK_NB) || unlink(path);
		close(fd);
		return rc;
	}
	return 1;
}

int disk_command(int argc,char **argv)
{
	struct stat st;
	if (stat("..",&st) || st.st_uid!=geteuid() || (st.st_mode&022) ||
	    (mkdir(DIRNAME,0700) && errno!=EEXIST) || lstat("../disks",&st) ||
	    !S_ISDIR(st.st_mode) || st.st_uid!=geteuid() || (st.st_mode&077)) {
		puts("需要私有的机器数据目录。");
		return 1;
	}
	int fd=open("pid",O_CREAT|O_RDWR|O_NOFOLLOW,0600);
	if (fd<0 || (argc && strcmp(argv[0],"list") && flock(fd,LOCK_EX|LOCK_NB))) {
		if (fd>=0) close(fd);
		puts("请先关机。");
		return 1;
	}
	int rc=command(argc,argv);
	if (!rc) {
		int dir=open(DIRNAME,O_DIRECTORY|O_RDONLY);
		if (dir<0 || fsync(dir)) rc=1;
		if (dir>=0) close(dir);
	}
	close(fd);
	if (rc) puts("操作失败，请检查磁盘名称、路径及选中状态。");
	return rc;
}

/* Only inspect whole GPT disks. Reuse the locked fd, never mount host filesystems. */
int disk_initrd(int fd, void **archive, size_t *length)
{
	struct stat st;
	uint64_t size, base, original;
	ext2_filsys fs = NULL;
	ext2_file_t file = NULL;
	ext2_ino_t ino;
	struct ext2_inode inode;
	char path[64], options[64];
	unsigned int got;
	int result = -1;

	if (fstat(fd, &st)) return -1;
	size = st.st_size;
	if (image_offset(fd, &size, &base)) return -1;
	if (!base || size < 1024) return 0;
	original = base;
	if (partition(fd, &size, &base, false, true)) return -1;
	if (base == original) return 0;
	snprintf(path, sizeof(path), "/proc/self/fd/%d", fd);
	snprintf(options, sizeof(options), "offset=%llu", (unsigned long long)base);
	if (ext2fs_open2(path, options, EXT2_FLAG_64BITS, 0, 0, unix_io_manager, &fs))
		return -1;
	if (ext2fs_blocks_count(fs->super) > size / fs->blocksize ||
	    ext2fs_namei_follow(fs, EXT2_ROOT_INO, EXT2_ROOT_INO, "/initrd.img", &ino) ||
	    ext2fs_read_inode(fs, ino, &inode) || !LINUX_S_ISREG(inode.i_mode) ||
	    !EXT2_I_SIZE(&inode) || EXT2_I_SIZE(&inode) > HKVM_INITRD_MAX ||
	    ext2fs_file_open(fs, ino, 0, &file))
		goto out;
	size_t len = EXT2_I_SIZE(&inode);
	void *buf = mmap(NULL, len, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	if (buf == MAP_FAILED) goto out;
	if (ext2fs_file_read(file, buf, len, &got) || got != len) {
		munmap(buf, len);
		goto out;
	}
	*archive = buf;
	*length = len;
	result = 1;
out:
	if (file) ext2fs_file_close(file);
	ext2fs_close(fs);
	return result;
}
