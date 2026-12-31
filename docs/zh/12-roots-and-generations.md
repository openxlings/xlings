# 根与代

[English](../12-roots-and-generations.md) | **简体中文**

SubOS 可以**作为 `/`** 呈现：它的 `/usr` 是包 payload 的视图，`/etc`、`/home`、`/var` 是这台机器自己的状态。
同一份声明可以作为沙箱进入、导出成容器镜像或磁盘，或者由内核直接启动。[Luban](https://github.com/luban-os/luban/blob/main/docs/zh/README.md) 就建立在这上面；
本章讲 xlings 这一侧。

## 根与它的所有者

根属于它的所有者。xlings 拥有它的内容——有哪些包、什么版本、安装与配置。所有者（Luban）决定根是什么并管理它的生命周期：
回滚、镜像与启动。根的目录树——`/usr` 的各代、`/etc`——由改动内容的程序在进程内用 base 的 SubOS 服务
（`luban.subos.service`）的根格式生成。所有者文件（`instance.json`：`kind`、`owner`、`enters`）在根创建时写入，不指明任何要运行的程序。
呈现不启动任何程序：链接、`/etc` 与加载器的库缓存由内容写出，在不能进入这个根的机器上也是如此。

```bash
luban new box --edition core                 # a root; luban hands xlings its owner file
xlings subos use box                          # enter: uid 0, its own /usr and /etc
xlings subos exec box -- sh -c 'gcc hello.c && ./a.out'
xlings subos exec box -- xlings install -y nginx   # installed inside: in its /usr/bin at once
xlings subos status box                       # the generation, the history, name conflicts
```

`xlings subos new <name> --rootfs` 需要声明 `"kind":"rootfs"` 的 `--owner <json>`；缺少时命令拒绝执行（`subos.luban_tier`）并给出所有者的命令。

`"enters": "owner"` 说明由所有者以自己的方式在根中启动程序。制作这样的根不向本机询问任何事情，`subos use`、`start`、`exec`
给出所有者的命令。没有这个键时由 xlings 进入，需要一次性设置的机器在下载任何东西之前被询问。

| 部分 | 内容 |
|---|---|
| `/usr` | 一代：指向 payload 的链接树——先是已注册的程序和库，再是各活跃包的 `bin/` 与 `lib/`（busybox 的 applet 就这样进入 `/usr/bin`） |
| `/etc` | 缺什么从包的 factory 文件补什么（`usr/share/factory/etc`）；系统用户只追加 |
| `/home`、`/var`、`/root` | 机器自己的；换代不改变它们 |

## 呈现

每一条改变根的 workspace 的命令（`install`、`use`、`remove`）在结束时呈现一次，与包的数量无关，因此回滚回到这条命令之前。xlings 写出内容表的下一代（程序、链接、根看到的本 home 视图、
workspace），由根的呈现者把它变成根。呈现者提交 `/usr` 的新一代（`<subos>/root` 指向 `root.gen/<k>`，切换是一次 rename，
放置好的代从不修改）、布置目录树并填充 `/etc`。呈现失败时根停在原来的代，然后逐个呈现这条命令的包：根拒绝的那个包与需要它的包被报告并恢复原状，其余的保留。

根在进程内呈现，不启动任何其他产品的程序。所有者文件指名了呈现者（`instance.json` 的 `presenter`）时，是为子系统不认识的视图
留下的扩展点：改为对实例目录运行包用 `presents = { <名字> = ... }` 声明的命令；没有已安装的包声明的呈现者被拒绝。旧版 luban 做的根把 `luban` 写作呈现者；这个名字按子系统自己的呈现者读，这样的根照常被呈现。

`xlings install`、`remove`、`use` 一步完成制作与采用一代。一代的 `/usr`、内容表与选择属于同一个编号，由一个指向决定哪一代在效：
中断的命令留下的是原来的一代。先试用再决定的所有者，先准备一代，再采用它（[接口](../specs/interface-ndjson-v1.md) §7.10，2026.12.31.1）。

在效的是那一代，不是声明。回滚之后 `xlings list` 列出那一代的包，并在旁边列出只在声明中的包，给出两个方向的命令：

```text
  ◆ xim:fish@4.9.3      not in effect · declared  Friendly interactive shell
  bring what is declared and not in effect into it: xlings install xim:fish@4.9.3
  declare it no longer: xlings remove xim:fish@4.9.3
```

`xlings subos upgrade` 把根换到另一个 edition，结果是一代：它的包、文件与 edition 的记录。随 edition 移动的包接替上一版本
提供的程序；用户自己换过版本的包仍归用户。失败时根保持原样，已下载的内容留给下一次。

## 回滚、导出与启动

这些属于呈现者（Luban：[环境](https://github.com/luban-os/luban/blob/main/docs/zh/03-environments.md)、
[镜像](https://github.com/luban-os/luban/blob/main/docs/zh/05-images.md)、
[机器](https://github.com/luban-os/luban/blob/main/docs/zh/06-machine.md)）：

```bash
luban history box                       # the generations
luban rollback box                      # back one: only the pointer moves
luban rollback box --to 3
luban export box box.tar.gz             # docker import / podman import / wsl --import
luban export box box.iso                # a live ISO: the root in memory
luban write box /dev/sdb                # over that whole drive: a machine starts from it
```

回滚把指向移到较早的一代，它所选的包随之恢复。导出携带 xlings 为它写出的系统 home（`subos __export-home`）：
实例成为镜像里默认的 SubOS，带上闭包里的每个 payload 和静态的 xlings。`xlings subos rollback`、`export`、`boot` 给出对应的 luban 命令。

## 域：镜像里的 home 在哪里

Linux 上普通用户可以指定镜像将来的 home 路径（`--domain`）：xlings 在用户拥有的私有 namespace 里构建，
把包装在这个逻辑路径上，数据保存在用户自己的 home 里。这需要可用的 bwrap 和 user namespace。

`luban new` 都这样建系统：里面的 home 是 `/xlings`，不与本机的 SubOS 共享 payload。系统归 Luban 管：本机上的
`xlings subos list` 用一行统计它们，`luban ls` 列出全部；用 xlings 的命令点名某个系统时不改动任何东西，而是给出对应的 `luban` 命令
（`luban enter box -- xlings install jq`）。在某个系统里，它自己的 xlings 只看得到它和它的视图，看不到同一个域里的其他系统。
系统在自己的 generation 里带着自己的运行时（`usr/lib/xlings-abi`），里面看到的是 `/xlings/abi`：两个用不同 glibc 的系统共享同样的 payload。

## 自己的发行版

```bash
luban new mydistro --edition core
xlings subos exec mydistro -- xlings install -y nginx
xlings subos pack mydistro --as myns:mydistro@1.0      # a SubOS package for your index
xlings subos diff box mydistro                         # what differs
```

把它写成模板见 [32](32-authoring-a-subos-template.md) 和 [Luban：edition](https://github.com/luban-os/luban/blob/main/docs/zh/02-editions.md)。

## 系统层

多用户机器上，管理员可以把包为所有人装一次；每个用户自己的版本优先：

```bash
sudo xlings install --system gcc cmake      # into /xlings, owned by root
cmake --version                              # a user: after their own packages, before the host's
```
