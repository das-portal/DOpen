/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
#include <glib.h>
static inline gboolean dopen_safe_tar_name(const char *name)
{
    g_autofree char *lower=g_ascii_strdown(name,-1);
    const char *suffixes[]={".tar",".tar.gz",".tgz",".tar.bz2",".tbz2",".tar.xz",".txz",".tar.zst",".tzst",NULL};
    for(guint i=0;suffixes[i];i++)if(g_str_has_suffix(lower,suffixes[i]))return TRUE;
    return FALSE;
}
static const char dopen_tar_script[] =
            "import os,sys,tarfile,tempfile,subprocess\n"
            "source,dest,action=sys.argv[1:]\n"
            "spool=None\n"
            "if source.lower().endswith(('.tar.zst','.tzst')):\n"
            " spool=tempfile.TemporaryFile(); size=0\n"
            " with subprocess.Popen(['zstd','-dc','--',source],stdout=subprocess.PIPE) as proc:\n"
            "  while True:\n"
            "   chunk=proc.stdout.read(1024*1024)\n"
            "   if not chunk: break\n"
            "   size+=len(chunk)\n"
            "   if size>5*1024**3: proc.kill();raise ValueError('TAR decompression safety limit exceeded')\n"
            "   spool.write(chunk)\n"
            "  if proc.wait(): raise ValueError('Zstandard decompression failed')\n"
            " spool.seek(0)\n"
            "with tarfile.open(source if spool is None else None,'r:*',fileobj=spool) as archive:\n"
            " members=[]; names=set(); total=0\n"
            " for m in archive:\n"
            "  parts=[p for p in m.name.split('/') if p not in ('','.')] \n"
            "  if not parts and m.isdir() and not m.name.startswith('/'): continue\n"
            "  if m.name.startswith('/') or '..' in parts or not parts or not (m.isdir() or m.isfile()):\n"
            "   raise ValueError('Unsafe TAR member: '+m.name)\n"
            "  key='/'.join(parts)\n"
            "  if key in names: raise ValueError('Duplicate TAR member: '+key)\n"
            "  names.add(key);total+=m.size\n"
            "  if len(names)>100000 or total>4*1024**3 or m.size<0: raise ValueError('TAR safety limit exceeded (100000 entries / 4 GiB)')\n"
            "  members.append((m,parts))\n"
            " if action=='extract':\n"
            "  root=os.open(dest,os.O_RDONLY|os.O_DIRECTORY|os.O_NOFOLLOW)\n"
            "  try:\n"
            "   for m,parts in members:\n"
            "    fd=os.dup(root)\n"
            "    try:\n"
            "     for part in parts[:-1]:\n"
            "      try: os.mkdir(part,0o700,dir_fd=fd)\n"
            "      except FileExistsError: pass\n"
            "      nxt=os.open(part,os.O_RDONLY|os.O_DIRECTORY|os.O_NOFOLLOW,dir_fd=fd);os.close(fd);fd=nxt\n"
            "     if m.isdir():\n"
            "      try: os.mkdir(parts[-1],0o700,dir_fd=fd)\n"
            "      except FileExistsError:\n"
            "       check=os.open(parts[-1],os.O_RDONLY|os.O_DIRECTORY|os.O_NOFOLLOW,dir_fd=fd);os.close(check)\n"
            "     else:\n"
            "      out=os.open(parts[-1],os.O_WRONLY|os.O_CREAT|os.O_EXCL|os.O_NOFOLLOW,0o600,dir_fd=fd)\n"
            "      with os.fdopen(out,'wb') as target,archive.extractfile(m) as data:\n"
            "       remaining=m.size\n"
            "       while remaining:\n"
            "        chunk=data.read(min(remaining,1024*1024))\n"
            "        if not chunk: raise ValueError('Truncated TAR member')\n"
            "        target.write(chunk);remaining-=len(chunk)\n"
            "    finally: os.close(fd)\n"
            "  finally: os.close(root)\n"
            " else:\n"
            "  for m,parts in members: print('/'.join(parts))\n"
            ;
