// SPDX-License-Identifier: GPL-2.0-only
/* Only read legacy linear QCOW2 layouts. New library disks are raw. */
#include <dirent.h>
#include <endian.h>
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#include <zlib.h>
#include "image.h"
#include "profile.h"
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
static int layout(int fd, uint64_t size, uint64_t *base)
{
	if (!size || size>LIMIT || size%512) return -1;
	uint64_t clusters=ceildiv(size,C), l2=ceildiv(clusters,C/8);
	uint64_t refs=ceildiv(3+l2+clusters,C/2-1), first=3+refs+l2;
	*base=first*C;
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
		if (io(fd,actual,C,i*C,false) || memcmp(actual,block,C)) return -1;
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

static int image_view(int fd, uint64_t *bytes, uint64_t *base, bool export_disk)
{
	unsigned char h[32];
	*base=0;
	if (*bytes<4) return 0;
	if (io(fd,h,4,0,false)) return -1;
	if (get32(h)!=MAGIC) return 0;
	if (io(fd,h,sizeof(h),0,false)) return -1;
	uint64_t size=get64(h+24);
	if (layout(fd,size,base) || *bytes!=size+*base) {
		fprintf(stderr,"Invalid or non-linear QCOW2. QCOW2 import is no longer supported.\n");
		errno=EINVAL;
		return -1;
	}
	*bytes=size;
	return partition(fd,bytes,base,export_disk,false);
}

int root_view(int fd, uint64_t *bytes, uint64_t *base)
{
	if (image_view(fd,bytes,base,false)) return -1;
	return *base ? 0 : partition(fd,bytes,base,false,false);
}

int image_offset(int fd, uint64_t *bytes, uint64_t *base)
{
	return image_view(fd,bytes,base,true);
}

static bool squash_fd(int fd)
{
	char magic[4];
	return !io(fd,magic,4,0,false) && !memcmp(magic,"hsqs",4);
}

bool squash_disk(const char *path)
{
	int fd=open(path,O_RDONLY|O_NONBLOCK|O_NOFOLLOW);
	if (fd<0) return false;
	bool ro=squash_fd(fd);
	close(fd);
	return ro;
}

static int extract(int src, int dst, uint64_t length)
{
	unsigned char buf[C];
	static const unsigned char zeros[C];
	if (length < 2048 || length > LIMIT || length % 512 ||
	    io(src,buf,4,0,false) || get32(buf)==MAGIC ||
	    (!squash_fd(src) && (io(src,buf,2,1080,false) || buf[0]!=0x53 || buf[1]!=0xef)) ||
	    ftruncate(dst,length)) return -1;
	for (uint64_t off=0; off<length; off+=C) {
		size_t n=length-off<C ? length-off : C;
		if (io(src,buf,n,off,false) ||
		    (memcmp(buf,zeros,n) && io(dst,buf,n,off,true))) return -1;
	}
	return 0;
}

bool disk_name_valid(const char *name)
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
	if (n<=0 || !disk_name_valid(name)) return -1;
	snprintf(path,128,DIRNAME "%s",name);
	return 1;
}

/* Android shared storage can reject flock even on ordinary downloads.
 * Only imported copies may fall back to checking the source after reading. */
int lock_import(int fd)
{
	if (!flock(fd, LOCK_SH | LOCK_NB)) return 0;
	if (errno != ENOSYS && errno != EOPNOTSUPP) return -1;
	fprintf(stderr, "源存储不支持文件锁，导入期间请勿修改源文件。\n");
	errno = 0;
	return 0;
}

int check_import(int fd, const struct stat *before)
{
	struct stat after;
	if (fstat(fd, &after)) return -1;
	if (after.st_size == before->st_size &&
	    after.st_mtim.tv_sec == before->st_mtim.tv_sec &&
	    after.st_mtim.tv_nsec == before->st_mtim.tv_nsec &&
	    after.st_ctim.tv_sec == before->st_ctim.tv_sec &&
	    after.st_ctim.tv_nsec == before->st_ctim.tv_nsec) return 0;
	errno = ESTALE;
	return -1;
}

static int import_disk(const char *src,const char *path)
{
	struct stat st;
	char temp[]=DIRNAME ".import-XXXXXX";
	int in=open(src,O_RDONLY|O_NONBLOCK|O_NOFOLLOW), out=-1, rc=1;
	if (in<0 || fstat(in,&st) || !S_ISREG(st.st_mode) || lock_import(in)) goto done;
	if ((out=mkstemp(temp))<0) goto done;
	if (extract(in,out,st.st_size) || fsync(out) || check_import(in,&st)) {
		fprintf(stderr,"导入失败，请检查空间及源盘。仅支持整盘 raw ext4 或 SquashFS。\n");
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

static int command(int argc,char **argv,const char *active,void (*print)(const char *,...))
{
	char current[128]="", path[128];
	int selected;
	if (active && argc == 1 && !strcmp(argv[0], "list")) {
		selected = !strncmp(active, DIRNAME, strlen(DIRNAME));
		if (selected) snprintf(current, sizeof(current), "%s", active);
	} else {
		selected = selected_disk(current);
	}
	if (selected<0) return 1;
	if (argc==1 && !strcmp(argv[0],"list")) {
		DIR *d=opendir(DIRNAME);
		if (!d) return 1;
		struct dirent *e;
		print("* 当前启动盘   容量 / 实占\n");
		if (!selected) print("* 默认盘\n");
		while ((e=readdir(d))) {
			struct stat st;
			if (!disk_name_valid(e->d_name) || fstatat(dirfd(d),e->d_name,&st,AT_SYMLINK_NOFOLLOW) ||
			    !S_ISREG(st.st_mode)) continue;
			unsigned char h[32];
			int fd=openat(dirfd(d),e->d_name,O_RDONLY|O_NOFOLLOW);
			if (fd<0) continue;
			bool sq=squash_fd(fd);
			bool qc=!io(fd,h,32,0,false) && get32(h)==MAGIC;
			close(fd);
			print("%c %s  %s  %.1f / %.1f MiB\n",selected && !strcmp(current+strlen(DIRNAME),e->d_name)?'*':' ',
			       e->d_name,sq?"SquashFS":qc?"旧版线性盘":"raw", (qc?get64(h+24):(uint64_t)st.st_size)/1048576.,st.st_blocks/2048.);
		}
		closedir(d);
		return 0;
	}
	if (argc==1 && !strcmp(argv[0],"default")) return selected && unlink(SELECTED);
	if (argc==3 && !strcmp(argv[0],"export") && argv[2][0]=='/') {
		const char *src=argv[1];
		if (disk_name_valid(src)) {
			snprintf(path,sizeof(path),DIRNAME "%s",src);
			src=path;
		} else if (*src!='/') return 1;
		return rootfs_export(src,argv[2]);
	}
	if (argc<2 || !disk_name_valid(argv[1])) return 1;
	snprintf(path,sizeof(path),DIRNAME "%s",argv[1]);
	if (argc==4 && (!strcmp(argv[0],"rootfs") || !strcmp(argv[0],"rootfs-account")) && argv[2][0]=='/')
		return rootfs_import(argv[2],path,argv[3],!strcmp(argv[0],"rootfs-account"));
	if (argc==3 && !strcmp(argv[0],"import") && argv[2][0]=='/') {
		if (!access(path,F_OK)) { puts("同名磁盘已存在"); return 1; }
		return import_disk(argv[2],path);
	}
	struct stat st;
	if (lstat(path,&st) || !S_ISREG(st.st_mode)) return 1;
	if (argc==2 && (!strcmp(argv[0],"use") || !strcmp(argv[0],"validate"))) {
		uint64_t bytes=st.st_size, base;
		int image=open(path,O_RDONLY|O_NOFOLLOW);
		if (image<0) return 1;
		unsigned char magic[2];
		int invalid=!squash_fd(image) && (image_view(image,&bytes,&base,false) || bytes<2048 ||
			io(image,magic,2,base+1080,false) || magic[0]!=0x53 || magic[1]!=0xef);
		close(image);
		if (invalid) return 1;
		if (!strcmp(argv[0],"validate")) return 0;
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
		char backup[128];
		snprintf(backup, sizeof(backup), DIRNAME ".bak.%s", argv[1]);
		int rc=flock(fd,LOCK_EX|LOCK_NB) || profile_references(path);
		if (!rc && (!lstat(backup, &st) || errno != ENOENT)) {
			puts("该盘仍有备份，请先在备份与恢复中处理备份。");
			rc = 1;
		}
		if (!rc) rc = unlink(path);
		close(fd);
		return rc;
	}
	return 1;
}

/* Only the Termux launcher installs a link in the private runtime.
 * Keep the same ownership and mode checks on its final directory. */
static int library_stat(struct stat *st)
{
	static const char target[] = "/data/data/com.termux/files/home/.local/share/hosted/disks";
	char path[sizeof(target)];
	if (lstat("../disks", st))
		return -1;
	if (!S_ISLNK(st->st_mode))
		return 0;
	if (geteuid() || st->st_uid ||
	    readlink("../disks", path, sizeof(path)) != sizeof(target)-1 ||
	    memcmp(path, target, sizeof(target)-1))
		return -1;
	return lstat(target, st);
}

bool disk_library_private(void)
{
	struct stat st;
	return !library_stat(&st) && S_ISDIR(st.st_mode) && st.st_uid == geteuid() &&
		!(st.st_mode & 077);
}

int disk_command_print(int argc,char **argv,const char *active,void (*print)(const char *,...))
{
	struct stat st;
	if (stat("..",&st) || st.st_uid!=geteuid() || (st.st_mode&022) ||
	    (mkdir(DIRNAME,0700) && errno!=EEXIST) || !disk_library_private()) {
		puts("需要私有的机器数据目录。");
		return 1;
	}
	int fd=open("pid",O_CREAT|O_RDWR|O_NOFOLLOW,0600);
	if (fd<0 || (argc && strcmp(argv[0],"list") && flock(fd,LOCK_EX|LOCK_NB))) {
		if (fd>=0) close(fd);
		puts("请先关机。");
		return 1;
	}
	int rc=command(argc,argv,active,print);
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

static void print_disk(const char *fmt,...)
{
	va_list args;
	va_start(args,fmt);
	vprintf(fmt,args);
	va_end(args);
}
int disk_command(int argc,char **argv)
{
	return disk_command_print(argc,argv,NULL,print_disk);
}
