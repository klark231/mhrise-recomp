package io.github.iamwilmar.mhriseport;

// What identifies this game in the user's files: the rest of the start screen is the same in every port.
// Lo que distingue a este juego en los archivos del usuario: el resto de la pantalla de inicio es igual en cada port.
final class Game {
    static final String NAME = "Monster Hunter Rise";
    static final String ROMFS_MARKER = "re_chunk_000.pak";  // relative to the RomFS root
    static final String DLC_MARKER = "re_dlc_000.pak";  // in the root of each DLC RomFS (null: game without DLC)

    // Match both the NPDM program ID and the first 20 bytes of the NSO module ID.
    static final Game INTERNATIONAL = new Game(0x0100B04011742000L, "16.0.1",
            "55d50ca1805e9c5bba508d601add852f255a32ba", ROMFS_MARKER + ".patch_015.pak");
    static final Game JAPAN_EXPERIMENTAL = new Game(0x0100559011740000L, "16.0.2 JP",
            "d2fd97779381fb9a836c674192d0133adbf4acac", ROMFS_MARKER + ".patch_016.pak");

    final long appId;
    final String version, buildId, updateMarker;

    private Game(long appId, String version, String buildId, String updateMarker) {
        this.appId = appId;
        this.version = version;
        this.buildId = buildId;
        this.updateMarker = updateMarker;
    }

    static Game forProgramId(long id) {
        if (id == INTERNATIONAL.appId) return INTERNATIONAL;
        if (id == JAPAN_EXPERIMENTAL.appId) return JAPAN_EXPERIMENTAL;
        return null;
    }
}
