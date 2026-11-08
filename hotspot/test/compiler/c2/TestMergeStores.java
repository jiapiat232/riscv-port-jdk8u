/*
 * Copyright (c) 2024, Oracle and/or its affiliates. All rights reserved.
 * DO NOT ALTER OR REMOVE COPYRIGHT NOTICES OR THIS FILE HEADER.
 *
 * This code is free software; you can redistribute it and/or modify it
 * under the terms of the GNU General Public License version 2 only, as
 * published by the Free Software Foundation.
 *
 * This code is distributed in the hope that it will be useful, but WITHOUT
 * ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or
 * FITNESS FOR A PARTICULAR PURPOSE.  See the GNU General Public License
 * version 2 for more details (a copy is included in the LICENSE file that
 * accompanied this code).
 *
 * You should have received a copy of the GNU General Public License version
 * 2 along with this work; if not, write to the Free Software Foundation,
 * Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301 USA.
 *
 * Please contact Oracle, 500 Oracle Parkway, Redwood Shores, CA 94065 USA
 * or visit www.oracle.com if you need additional information or have any
 * questions.
 */

/*
 * @test
 * @bug 8318446 8331054 8331252 8331311 8347405
 * @summary Test C2 MergeStores optimization for primitive arrays (constants, little-endian, big-endian)
 * @run main/othervm -Xbatch -XX:CompileCommand=dontinline,TestMergeStores::test* -XX:+MergeStores TestMergeStores
 * @run main/othervm -Xbatch -XX:CompileCommand=dontinline,TestMergeStores::test* -XX:-MergeStores TestMergeStores
 */

import java.util.Arrays;

public class TestMergeStores {

    static void testByteConst4(byte[] a, int i) {
        a[i + 0] = (byte) 0x11;
        a[i + 1] = (byte) 0x22;
        a[i + 2] = (byte) 0x33;
        a[i + 3] = (byte) 0x44;
    }

    static void testByteConst8(byte[] a, int i) {
        a[i + 0] = (byte) 0x01;
        a[i + 1] = (byte) 0x23;
        a[i + 2] = (byte) 0x45;
        a[i + 3] = (byte) 0x67;
        a[i + 4] = (byte) 0x89;
        a[i + 5] = (byte) 0xab;
        a[i + 6] = (byte) 0xcd;
        a[i + 7] = (byte) 0xef;
    }

    static void testShortConst4(short[] a, int i) {
        a[i + 0] = (short) 0x1122;
        a[i + 1] = (short) 0x3344;
        a[i + 2] = (short) 0x5566;
        a[i + 3] = (short) 0x7788;
    }

    static void testIntConst2(int[] a, int i) {
        a[i + 0] = 0x12345678;
        a[i + 1] = 0x9abcdef0;
    }

    static void testPutIntLE(byte[] a, int i, int v) {
        a[i + 0] = (byte) (v);
        a[i + 1] = (byte) (v >> 8);
        a[i + 2] = (byte) (v >> 16);
        a[i + 3] = (byte) (v >> 24);
    }

    static void testPutLongLE(byte[] a, int i, long v) {
        a[i + 0] = (byte) (v);
        a[i + 1] = (byte) (v >> 8);
        a[i + 2] = (byte) (v >> 16);
        a[i + 3] = (byte) (v >> 24);
        a[i + 4] = (byte) (v >> 32);
        a[i + 5] = (byte) (v >> 40);
        a[i + 6] = (byte) (v >> 48);
        a[i + 7] = (byte) (v >> 56);
    }

    static void testPutShortBE(byte[] a, int i, int v) {
        a[i + 0] = (byte) (v >> 8);
        a[i + 1] = (byte) (v);
    }

    static void testPutIntBE(byte[] a, int i, int v) {
        a[i + 0] = (byte) (v >> 24);
        a[i + 1] = (byte) (v >> 16);
        a[i + 2] = (byte) (v >> 8);
        a[i + 3] = (byte) (v);
    }

    static void testPutLongBE(byte[] a, int i, long v) {
        a[i + 0] = (byte) (v >> 56);
        a[i + 1] = (byte) (v >> 48);
        a[i + 2] = (byte) (v >> 40);
        a[i + 3] = (byte) (v >> 32);
        a[i + 4] = (byte) (v >> 24);
        a[i + 5] = (byte) (v >> 16);
        a[i + 6] = (byte) (v >> 8);
        a[i + 7] = (byte) (v);
    }

    public static void main(String[] args) {
        byte[] b1 = new byte[64];
        byte[] b2 = new byte[64];
        short[] s1 = new short[32];
        int[] i1 = new int[16];

        for (int iter = 0; iter < 20000; iter++) {
            int idx = iter & 7;
            testByteConst4(b1, idx);
            if (b1[idx] != 0x11 || b1[idx + 1] != 0x22 || b1[idx + 2] != 0x33 || b1[idx + 3] != 0x44) {
                throw new RuntimeException("testByteConst4 failed at iter " + iter);
            }

            testByteConst8(b1, idx);
            if (b1[idx] != 0x01 || b1[idx + 1] != 0x23 || b1[idx + 2] != 0x45 || b1[idx + 3] != 0x67 ||
                b1[idx + 4] != (byte) 0x89 || b1[idx + 5] != (byte) 0xab || b1[idx + 6] != (byte) 0xcd || b1[idx + 7] != (byte) 0xef) {
                throw new RuntimeException("testByteConst8 failed at iter " + iter);
            }

            testShortConst4(s1, idx);
            if (s1[idx] != (short) 0x1122 || s1[idx + 1] != (short) 0x3344 ||
                s1[idx + 2] != (short) 0x5566 || s1[idx + 3] != (short) 0x7788) {
                throw new RuntimeException("testShortConst4 failed at iter " + iter);
            }

            testIntConst2(i1, idx);
            if (i1[idx] != 0x12345678 || i1[idx + 1] != 0x9abcdef0) {
                throw new RuntimeException("testIntConst2 failed at iter " + iter);
            }

            int v = 0x13579bdf ^ iter;
            testPutIntLE(b1, idx, v);
            if (b1[idx + 0] != (byte) v || b1[idx + 1] != (byte) (v >> 8) ||
                b1[idx + 2] != (byte) (v >> 16) || b1[idx + 3] != (byte) (v >> 24)) {
                throw new RuntimeException("testPutIntLE failed at iter " + iter);
            }

            long lv = 0x0123456789abcdefL ^ iter;
            testPutLongLE(b1, idx, lv);
            for (int k = 0; k < 8; k++) {
                if (b1[idx + k] != (byte) (lv >> (k * 8))) {
                    throw new RuntimeException("testPutLongLE failed at iter " + iter + " k=" + k);
                }
            }

            testPutShortBE(b2, idx, v);
            if (b2[idx + 0] != (byte) (v >> 8) || b2[idx + 1] != (byte) v) {
                throw new RuntimeException("testPutShortBE failed at iter " + iter);
            }

            testPutIntBE(b2, idx, v);
            if (b2[idx + 0] != (byte) (v >> 24) || b2[idx + 1] != (byte) (v >> 16) ||
                b2[idx + 2] != (byte) (v >> 8) || b2[idx + 3] != (byte) v) {
                throw new RuntimeException("testPutIntBE failed at iter " + iter);
            }

            testPutLongBE(b2, idx, lv);
            for (int k = 0; k < 8; k++) {
                if (b2[idx + k] != (byte) (lv >> ((7 - k) * 8))) {
                    throw new RuntimeException("testPutLongBE failed at iter " + iter + " k=" + k);
                }
            }
        }
        System.out.println("TestMergeStores PASSED!");
    }
}
