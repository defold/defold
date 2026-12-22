// Copyright 2020-2026 The Defold Foundation
// Copyright 2014-2020 King
// Copyright 2009-2014 Ragnar Svensson, Christian Murray
// Licensed under the Defold License version 1.0 (the "License"); you may not use
// this file except in compliance with the License.
//
// You may obtain a copy of the License, together with FAQs at
// https://www.defold.com/license
//
// Unless required by applicable law or agreed to in writing, software distributed
// under the License is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR
// CONDITIONS OF ANY KIND, either express or implied. See the License for the
// specific language governing permissions and limitations under the License.

package com.defold.util;

import com.sun.jna.Library;
import com.sun.jna.Native;
import com.sun.jna.Platform;
import com.sun.jna.Pointer;
import com.sun.jna.platform.linux.XAttr;
import com.sun.jna.platform.linux.XAttrUtil;
import com.sun.jna.platform.win32.Kernel32;
import com.sun.jna.platform.win32.Win32Exception;
import com.sun.jna.platform.win32.WinBase;
import com.sun.jna.platform.win32.WinDef.DWORD;
import com.sun.jna.platform.win32.WinNT;

import java.io.IOException;
import java.nio.file.FileSystemException;
import java.nio.file.Files;
import java.nio.file.LinkOption;
import java.nio.file.Path;

/** File attributes that Java's standard file attribute views omit. */
public final class NativeFileAttributes {
    private NativeFileAttributes() {}

    /** Returns whether the file at the resolved absolute path has multiple hard links. */
    public static boolean hasMultipleLinks(Path path) throws IOException {
        if (!Platform.isWindows()) {
            return ((Number) Files.getAttribute(path, "unix:nlink", LinkOption.NOFOLLOW_LINKS)).longValue() > 1;
        }

        // Use extended paths for long local and UNC names.
        String name = path.toString();
        if (!name.startsWith("\\\\?\\")) {
            name = name.startsWith("\\\\") ? "\\\\?\\UNC\\" + name.substring(2) : "\\\\?\\" + name;
        }
        try {
            Kernel32 kernel = Kernel32.INSTANCE;
            WinNT.HANDLE handle = kernel.CreateFile(name, WinNT.FILE_READ_ATTRIBUTES,
                    WinNT.FILE_SHARE_READ | WinNT.FILE_SHARE_WRITE | WinNT.FILE_SHARE_DELETE,
                    null, WinNT.OPEN_EXISTING, WinNT.FILE_FLAG_OPEN_REPARSE_POINT, null);
            if (WinBase.INVALID_HANDLE_VALUE.equals(handle)) {
                throw new Win32Exception(kernel.GetLastError());
            }
            try {
                WinBase.FILE_STANDARD_INFO info = new WinBase.FILE_STANDARD_INFO();
                if (!kernel.GetFileInformationByHandleEx(handle, WinBase.FileStandardInfo,
                        info.getPointer(), new DWORD(info.size()))) {
                    throw new Win32Exception(kernel.GetLastError());
                }
                info.read();
                return info.NumberOfLinks > 1;
            } finally {
                kernel.CloseHandle(handle);
            }
        } catch (Win32Exception | LinkageError error) {
            throw new IOException("Could not check the hard link count of " + path, error);
        }
    }

    private static final String LINUX_ACCESS_ACL = "system.posix_acl_access";

    private static boolean hasLinuxAccessAcl(Path path) throws IOException {
        long size = XAttr.INSTANCE.lgetxattr(path.toString(), LINUX_ACCESS_ACL, (Pointer) null, XAttr.size_t.ZERO).longValue();
        if (size >= 0) {
            return true;
        }
        int error = Native.getLastError();
        if (error == XAttr.ENODATA || error == XAttr.ENOTSUP) {
            return false;
        }
        throw new FileSystemException(path.toString(), null, "Could not read access ACL, errno " + error);
    }

    private interface MacAcl extends Library {
        MacAcl INSTANCE = Native.load(Platform.C_LIBRARY_NAME, MacAcl.class);
        int ACL_TYPE_EXTENDED = 0x100;
        int ENOENT = 2;
        int ENOTSUP = 45;

        Pointer acl_get_link_np(String path, int type);
        Pointer acl_init(int count);
        int acl_set_link_np(String path, int type, Pointer acl);
        int acl_free(Pointer acl);
    }

    private static Pointer readMacAcl(Path path) throws IOException {
        Pointer acl = MacAcl.INSTANCE.acl_get_link_np(path.toString(), MacAcl.ACL_TYPE_EXTENDED);
        if (acl == null) {
            int error = Native.getLastError();
            // Darwin also returns ENOENT when the file exists but has no ACL.
            if (error != MacAcl.ENOTSUP && !(error == MacAcl.ENOENT && Files.exists(path, LinkOption.NOFOLLOW_LINKS))) {
                throw new FileSystemException(path.toString(), null, "Could not read access ACL, errno " + error);
            }
        }
        return acl;
    }

    private static void setMacAclAndFree(Path path, Pointer acl) throws IOException {
        try {
            if (MacAcl.INSTANCE.acl_set_link_np(path.toString(), MacAcl.ACL_TYPE_EXTENDED, acl) != 0) {
                throw new FileSystemException(path.toString(), null, "Could not set access ACL, errno " + Native.getLastError());
            }
        } finally {
            MacAcl.INSTANCE.acl_free(acl);
        }
    }

    /** Removes the entire access ACL, including explicit and inherited entries, on Linux and macOS. */
    public static void clearAccessAcl(Path path) throws IOException {
        try {
            if (Platform.isLinux() && hasLinuxAccessAcl(path)) {
                XAttrUtil.lRemoveXAttr(path.toString(), LINUX_ACCESS_ACL);
            } else if (Platform.isMac()) {
                Pointer acl = readMacAcl(path);
                if (acl != null) {
                    MacAcl.INSTANCE.acl_free(acl);
                    Pointer empty = MacAcl.INSTANCE.acl_init(0);
                    if (empty == null) {
                        throw new IOException("Could not allocate an empty ACL for " + path);
                    }
                    setMacAclAndFree(path, empty);
                }
            }
        } catch (LinkageError error) {
            throw new IOException("Could not clear the access ACL of " + path, error);
        }
    }

    /**
     * Copies the source file's access ACL to the destination on Linux and macOS.
     * If the source has no access ACL, the destination's ACL is unchanged.
     */
    public static void copyAccessAcl(Path source, Path destination) throws IOException {
        try {
            if (Platform.isLinux() && hasLinuxAccessAcl(source)) {
                byte[] acl = XAttrUtil.lGetXAttrBytes(source.toString(), LINUX_ACCESS_ACL);
                XAttrUtil.lSetXAttr(destination.toString(), LINUX_ACCESS_ACL, acl);
            } else if (Platform.isMac()) {
                Pointer acl = readMacAcl(source);
                if (acl != null) {
                    setMacAclAndFree(destination, acl);
                }
            }
        } catch (LinkageError error) {
            throw new IOException("Could not copy the access ACL of " + source, error);
        }
    }
}
