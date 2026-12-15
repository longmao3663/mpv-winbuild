package dev.hdr210.hardwarebridge;

final class Failure extends Exception {
    private static final long serialVersionUID = 1L;
    Failure(String gate) { super(gate); }
}
