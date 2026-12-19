package com.example;

class Boot {
    private static final String USING_DIR = "%s:INFO:Using key directory: %s%n";

    void start(String name, String key, String dir) {
        System.out.printf("%s:INFO:Found main class: %s for key: %s%n", Instant.now(), name, key);
        System.out.printf(USING_DIR, Instant.now(), dir);
        LOG.info("Found {}", name);
    }
}
