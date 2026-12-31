# kilons v0.6.24 核心命令

基于 v0.6.23 的原生命令和 pksh。命令位于 `/bin`，`cd` 是 pksh 内建命令，
因为切换目录必须作用于当前 shell。使用 `help`、`ls /bin` 和下列示例查看。

## 文件和目录

| 命令 | 用法和功能 |
| --- | --- |
| `ls` | `ls -lah /bin`、`ls -Rt /tmp`。支持隐藏项、详细权限和用户组、符号链接、递归、按时间或大小排序。 |
| `cd` | `cd /home/kilons`、`cd -`。pksh 内建命令。 |
| `cat` | `cat -n file`，支持标准输入和多个文件。 |
| `cp` | `cp -a source destination`、`cp -RL source dir`。支持递归、链接策略、时间和权限保留，检测复制到自身。 |
| `mv` | `mv -nv source destination`。优先重命名，跨文件系统时复制后移除源。 |
| `rm` | `rm -rf dir`。递归时不跟随符号链接，拒绝删除根目录或末尾为 `.`、`..` 的路径。 |
| `mkdir` / `rmdir` | `mkdir -p -m 755 a/b`、`rmdir -p a/b`。 |
| `chmod` | `chmod -R u+rwX,go-rwx dir` 或 `chmod 640 file`。 |
| `chown` | `sudo chown -R kilons:kilons dir`。支持数字和账户名称，`-h` 作用于链接本身。 |
| `echo` | `echo -ne 'one\\ntwo'`。支持 `-n`、`-e`、`-E` 和常见转义。 |

默认 ISO 根文件系统只读。测试写入请使用 `/tmp` 或已安装的可写根文件系统。

## 搜索

- `grep -rni 'pattern' /path` 支持基本正则表达式、`-E` 扩展正则、`-F` 固定字符串、
  `-i` 忽略大小写、`-v` 反选、`-n` 行号、`-c` 计数、`-l` 文件名、`-q` 静默、
  `-e` 多个模式和 `-f` 模式文件。退出码 0 表示匹配，1 表示无匹配，2 表示错误。
- `find /tmp -type f -name '*.txt' -print` 支持 `-iname`、`-path`、`-size`、
  `-mtime`、`-perm`、`-uid`、`-gid`、`-maxdepth`、`-mindepth`、
  `-print0`、`-prune`、`-exec ... {} ';'` 和布尔表达式。

## 系统管理

- `ps -a` 或 `ps -p 1` 显示进程、父进程、用户、状态和累计 CPU 时间。
- `top -b -n 3 -d 2` 定期输出进程和 CPU 使用率，交互模式用 Ctrl+C 退出。
- `dmesg` 输出内核控制台保存的启动和诊断消息。日志容量有限。
- `mount` 列出现有挂载。root 可用 `mount -t kilofs /dev/disk1 /tmp/test`
  挂载已存在的目录，先用 `mkdir -p /tmp/test` 创建挂载点，再用 `umount /tmp/test` 卸载。KILOFS 附加挂载为只读，
  最多两个。另支持 `-t vfat` 的只读 FAT32 挂载，需设备已被识别且未挂载。
  正被打开的挂载会返回忙。检查设备编号请用 `lsblk`。
- `sudo -n command ...` 根据 root 拥有的 `/etc/sudoers` 授权执行。
  默认允许 kilons 用户通过 NOPASSWD 执行 root 命令。当前只解析单用户、
  `ALL=(root) NOPASSWD: ALL` 或绝对命令路径规则。没有密码认证和完整 sudoers 语法。
  命令路径及其目录必须由 root 拥有且不可由组或其他用户写入。生产部署前应审查策略。

## 归档和下载

```sh
cd /tmp
mkdir -p example
echo hello > example/message
tar -czf example.tar.gz example
tar -tzf example.tar.gz
gzip -t example.tar.gz
wget -O page.html https://example.com/
curl -fL -o page.html https://example.com/
```

- `tar -c|-x|-t [-zv] [-f archive]` 支持 ustar 普通文件、目录和符号链接。
  解包拒绝绝对路径、父目录穿越和通过符号链接的路径。暂不处理 PAX、GNU 扩展、
  硬链接和设备节点。
- `gzip -dctf` 支持压缩、解压、校验和多成员 gzip；解压校验 CRC。
- `curl -I|-i|-L|-f|-s|-S|-o file` 和 `wget -q -O file` 支持 HTTP/1.1、
  HTTPS、重定向、Content-Length 和 chunked。curl 默认不跟随重定向，wget 默认跟随。
  HTTPS 使用 BearSSL TLS 1.2，验证证书链、主机名和有效期，拒绝 HTTPS 降级到 HTTP。
  根证书位于 `/etc/ssl/cert.pem`，可用 `SSL_CERT_FILE` 指定其他 PEM 信任库。
  TLS 需要可用的 RDRAND 和正确的系统时间。暂不支持 IP 地址证书、TLS 1.3、
  代理、上传、Cookie 或认证。下载行为也依赖网络和 DNS 配置。