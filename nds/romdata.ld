/* Lays out everything that the N64 game loads through DMA in a single file, stored in NitroFS.
 * Segments keep their N64 addresses and the *SegmentRomStart symbols are offsets in the file. */

#define BEGIN_SEG(name, addr) \
    _##name##SegmentStart = ADDR(.name); \
    _##name##SegmentRomStart = __romPos; \
    .name addr : AT(__romPos)

/* Every segment is padded so that DMA sizes can be rounded up */
#define END_SEG(name) \
    _##name##SegmentEnd = ADDR(.name) + SIZEOF(.name); \
    _##name##SegmentRomEnd = __romPos + SIZEOF(.name); \
    _##name##SegmentSize = SIZEOF(.name); \
    __romPos += ALIGN(SIZEOF(.name), 0x10);

SECTIONS
{
   __romPos = 0;

   /* No segment may start at offset 0, as the game uses it as NULL */
   .header 0 : AT(0) { LONG(0x34364B4D); . = ALIGN(0x10); }
   __romPos = 0x10;

   /* 0x02000000 132B50-145470 [12920] (copied to 0x8027B5E0) */
   /* common textures, decompressed and set as segment 0x0D */
   BEGIN_SEG(common_textures, 0x0D000000)
   {
      BUILD_DIR/assets/code/common_data/common_data.mio0.o(.data);
      . = ALIGN(0x10);
   }
   END_SEG(common_textures)

   /* 0x0F000000 145470-63E278 [4F8E08] */
   /* compressed kart textures and palettes */
   BEGIN_SEG(kart_textures, 0x0F000000) SUBALIGN(0x10)
   {
      BUILD_DIR/data/karts/luigi_kart.o(.data);
      BUILD_DIR/data/karts/mario_kart.o(.data);
      BUILD_DIR/data/karts/yoshi_kart.o(.data);
      BUILD_DIR/data/karts/peach_kart.o(.data);
      BUILD_DIR/data/karts/wario_kart.o(.data);
      BUILD_DIR/data/karts/toad_kart.o(.data);
      BUILD_DIR/data/karts/donkeykong_kart.o(.data);
      BUILD_DIR/data/karts/bowser_kart.o(.data);
      BUILD_DIR/courses/staff_ghost_data.o(.data);
   }
   END_SEG(kart_textures)

   /* 0x0F000000: 641F70-724220 */
   BEGIN_SEG(other_textures, 0x0F000000)
   {
      BUILD_DIR/data/other_textures.o(.data);
      . = ALIGN(0x10);
   }
   END_SEG(other_textures)

   /* 0x0A000000 729A30-7E684F [BCE20] */
   BEGIN_SEG(textures_0a, 0x0A000000)
   {
      BUILD_DIR/data/course_player_selection.o(.data);
      BUILD_DIR/data/texture_data_2.o(.data);
      . = ALIGN(0x10);
   }
   END_SEG(textures_0a)

   /* 0x0B000000 7FA3C0-821D10 [27950] */
   BEGIN_SEG(textures_0b, 0x0B000000)
   {
      BUILD_DIR/data/texture_tkmk00.o(.data);
      . = ALIGN(0x10);
   }
   END_SEG(textures_0b)

   /* TODO: 0x825800 -> 0x8028B230 (0x100) ...
            0x828400 -> 0x8028DE30 (0xD0) */
   BEGIN_SEG(ceremonyData, 0x0B000000)
   {
      BUILD_DIR/assets/code/ceremony_data/ceremony_data.mio0.o(.data);
      . = ALIGN(0x10);
   }
   END_SEG(ceremonyData)

   BEGIN_SEG(startupLogo, 0x06000000)
   {
      BUILD_DIR/assets/code/startup_logo/startup_logo.mio0.o(.data);
      . = ALIGN(0x10);
   }
   END_SEG(startupLogo)


   /* Segment Six Course Data (Displaylists, models, textures, course paths, etc.) */

   #define COURSE_DATA_SEG(dir, name) \
      BEGIN_SEG(name##_mio0, 0x06000000) \
      { \
         BUILD_DIR/courses/dir/course_data.mio0.o(.data); \
         . = ALIGN(0x10); \
      } \
      END_SEG(name##_mio0)

   COURSE_DATA_SEG(mario_raceway,course_mario_raceway_dl)
   COURSE_DATA_SEG(choco_mountain,course_choco_mountain_dl)
   COURSE_DATA_SEG(bowsers_castle,course_bowsers_castle_dl)
   COURSE_DATA_SEG(banshee_boardwalk,course_banshee_boardwalk_dl)
   COURSE_DATA_SEG(yoshi_valley,course_yoshi_valley_dl)
   COURSE_DATA_SEG(frappe_snowland,course_frappe_snowland_dl)
   COURSE_DATA_SEG(koopa_troopa_beach,course_koopa_troopa_beach_dl)
   COURSE_DATA_SEG(royal_raceway,course_royal_raceway_dl)
   COURSE_DATA_SEG(luigi_raceway,course_luigi_raceway_dl)
   COURSE_DATA_SEG(moo_moo_farm,course_moo_moo_farm_dl)
   COURSE_DATA_SEG(toads_turnpike,course_toads_turnpike_dl)
   COURSE_DATA_SEG(kalimari_desert,course_kalimari_desert_dl)
   COURSE_DATA_SEG(sherbet_land,course_sherbet_land_dl)
   COURSE_DATA_SEG(rainbow_road,course_rainbow_road_dl)
   COURSE_DATA_SEG(wario_stadium,course_wario_stadium_dl)
   COURSE_DATA_SEG(block_fort,course_block_fort_dl)
   COURSE_DATA_SEG(skyscraper,course_skyscraper_dl)
   COURSE_DATA_SEG(double_deck,course_double_deck_dl)
   COURSE_DATA_SEG(dks_jungle_parkway,course_dks_jungle_parkway_dl)
   COURSE_DATA_SEG(big_donut,course_big_donut_dl)

   #define COURSE_OFFSETS_SEG(dir, name) \
      BEGIN_SEG(name, 0x09000000) \
      { \
         BUILD_DIR/courses/dir/course_offsets.o(.data*); \
         BUILD_DIR/courses/dir/course_offsets.o(.rodata*); \
         . = ALIGN(0x10); \
      } \
      END_SEG(name)

   COURSE_OFFSETS_SEG(mario_raceway,course_mario_raceway_offsets)
   COURSE_OFFSETS_SEG(choco_mountain,course_choco_mountain_offsets)
   COURSE_OFFSETS_SEG(bowsers_castle,course_bowsers_castle_offsets)
   COURSE_OFFSETS_SEG(banshee_boardwalk,course_banshee_boardwalk_offsets)
   COURSE_OFFSETS_SEG(yoshi_valley,course_yoshi_valley_offsets)
   COURSE_OFFSETS_SEG(frappe_snowland,course_frappe_snowland_offsets)
   COURSE_OFFSETS_SEG(koopa_troopa_beach,course_koopa_troopa_beach_offsets)
   COURSE_OFFSETS_SEG(royal_raceway,course_royal_raceway_offsets)
   COURSE_OFFSETS_SEG(luigi_raceway,course_luigi_raceway_offsets)
   COURSE_OFFSETS_SEG(moo_moo_farm,course_moo_moo_farm_offsets)
   COURSE_OFFSETS_SEG(toads_turnpike,course_toads_turnpike_offsets)
   COURSE_OFFSETS_SEG(kalimari_desert,course_kalimari_desert_offsets)
   COURSE_OFFSETS_SEG(sherbet_land,course_sherbet_land_offsets)
   COURSE_OFFSETS_SEG(rainbow_road,course_rainbow_road_offsets)
   COURSE_OFFSETS_SEG(wario_stadium,course_wario_stadium_offsets)
   COURSE_OFFSETS_SEG(block_fort,course_block_fort_offsets)
   COURSE_OFFSETS_SEG(skyscraper,course_skyscraper_offsets)
   COURSE_OFFSETS_SEG(double_deck,course_double_deck_offsets)
   COURSE_OFFSETS_SEG(dks_jungle_parkway,course_dks_jungle_parkway_offsets)
   COURSE_OFFSETS_SEG(big_donut,course_big_donut_offsets)

   /* Segment 0xF Course Geography (0x4 uncompressed) and Segment 0x7 Packed Displaylists */
   
   #define COURSE_VERT_SEG(dir, name) \
      BEGIN_SEG(name, 0x0F000000) \
      { \
         BUILD_DIR/courses/dir/course_geography.mio0.o(.data); \
         . = ALIGN(0x10); \
      } \
      END_SEG(name)

   COURSE_VERT_SEG(mario_raceway,mario_raceway_vertex)
   COURSE_VERT_SEG(choco_mountain,choco_mountain_vertex)
   COURSE_VERT_SEG(bowsers_castle,bowsers_castle_vertex)
   COURSE_VERT_SEG(banshee_boardwalk,banshee_boardwalk_vertex)
   COURSE_VERT_SEG(yoshi_valley,yoshi_valley_vertex)
   COURSE_VERT_SEG(frappe_snowland,frappe_snowland_vertex)
   COURSE_VERT_SEG(koopa_troopa_beach,koopa_troopa_beach_vertex)
   COURSE_VERT_SEG(royal_raceway,royal_raceway_vertex)
   COURSE_VERT_SEG(luigi_raceway,luigi_raceway_vertex)
   COURSE_VERT_SEG(moo_moo_farm,moo_moo_farm_vertex)
   COURSE_VERT_SEG(toads_turnpike,toads_turnpike_vertex)
   COURSE_VERT_SEG(kalimari_desert,kalimari_desert_vertex)
   COURSE_VERT_SEG(sherbet_land,sherbet_land_vertex)
   COURSE_VERT_SEG(rainbow_road,rainbow_road_vertex)
   COURSE_VERT_SEG(wario_stadium,wario_stadium_vertex)
   COURSE_VERT_SEG(block_fort,block_fort_vertex)
   COURSE_VERT_SEG(skyscraper,skyscraper_vertex)
   COURSE_VERT_SEG(double_deck,double_deck_vertex)
   COURSE_VERT_SEG(dks_jungle_parkway,dks_jungle_parkway_vertex)
   COURSE_VERT_SEG(big_donut,big_donut_vertex)

   BEGIN_SEG(audio_banks, 0x0)
   {
      BUILD_DIR/data/sound_data/audiobanks.o(.data);
   }
   END_SEG(audio_banks)
   BEGIN_SEG(audio_tables, 0x13840)
   {
      BUILD_DIR/data/sound_data/audiotables.o(.data);
   }
   END_SEG(audio_tables)
   BEGIN_SEG(sequences, 0x25FD00)
   {
      BUILD_DIR/data/sound_data/sequences.o(.data);
      . = ALIGN(0x40);
   }
   END_SEG(sequences)
   BEGIN_SEG(instrument_sets, .)
   {
      BUILD_DIR/data/sound_data/instrument_sets.o(.data);
   }
   END_SEG(instrument_sets)

   /DISCARD/ :
   {
      *(*);
   }
}
