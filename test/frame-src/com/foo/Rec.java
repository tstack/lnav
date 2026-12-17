package com.foo;

public class Rec {
    static void down(int n) {
        down(n + 1);
    }

    public static void start() {
        down(0);
    }
}
