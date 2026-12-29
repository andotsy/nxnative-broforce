# Unity texture streaming observations, Broforce 1.1.3167 only.
# The rewriter checks each original word, then replays it after a callback.
# 38 = OBS_BROFORCE_TEXTURE. The high bits select the event.
OBS = {'e6f75241a0b6a74f83d3e22e48e8e664': [
    (0x198bb94, 38 | (1 << 8), 'b9400e68', 'Upload ring descriptor allocation returned'),
    (0x198bc20, 38 | (2 << 8), 'b90012a0', 'Upload ring data allocation size and alignment'),
    (0x198bc28, 38 | (3 << 8), 'f90002a0', 'Upload ring data allocation returned'),
    (0x198b8a4, 38 | (4 << 8), '8b2c41bb', 'Select upload ring base and offset'),
    (0x198b9c4, 38 | (5 << 8), 'f90016bb', 'Assign texture read destination'),
    (0x19aeee0, 38 | (6 << 8), 'd10143ff', 'Submit read request'),
    (0x19af81c, 38 | (7 << 8), 'f9401782', 'Worker about to load destination'),
    (0x1833bf0, 38 | (8 << 8), 'd100c3ff', 'File read actual destination and size'),
    (0x1d87ed4, 38 | (9 << 8), 'aa1903e2', 'Archive chunk immediately before memcpy'),
    (0x198b3ac, 38 | (10 << 8), 'b9400e81', 'Release ring on shutdown'),
    (0x198baf0, 38 | (11 << 8), 'b9400e81', 'Release idle ring'),
    (0x198bb40, 38 | (12 << 8), 'b9400e81', 'Release old ring before resize'),
    (0x198b9d8, 38 | (13 << 8), '2a1f03e0', 'No queued upload this pass'),
    (0x19af824, 38 | (14 << 8), 'f9401b93', 'Worker read returned'),
    (0x186b478, 38 | (15 << 8), 'a902ea68', 'Alternate read producer assigns buffer'),
    (0x198b3b4, 38 | (16 << 8), '321d07e1', 'Release host ring at shutdown before descriptor deletion'),
    (0x198baf8, 38 | (17 << 8), '321d07e1', 'Release host ring on idle before descriptor deletion'),
    (0x198bb48, 38 | (18 << 8), '321d07e1', 'Release host ring on resize before descriptor deletion'),
    # 39 = OBS_BROFORCE_DISPLAY (hle_broforce_display.c): the function at 0x1af9d80 returns the player's render size by
    # operation and performance mode. Each gate sits on the instruction after a width is loaded.
    (0x1af9da0, 39 | (1 << 8), '52805a16', 'Default and handheld render width 1280 in w23'),
    (0x1af9e34, 39 | (2 << 8), '52808709', 'Console render width 1920 in w8, both modes checked'),
    (0x1af9e50, 39 | (2 << 8), 'b9000288', 'Console render width 1920 in w8'),
    # Matrix4x4f::SetPerspective's entry, with the field of view in s0 and the aspect in s1. Nine callers build a
    # perspective projection through it: the camera's own matrix (0x1a3e71c), its second cached one (0x1a462ac), the
    # helper that takes the field of view and aspect from its caller (0x1a46330) and six outside the camera
    (0x18a6130, 39 | (3 << 8), 'fc1c0fec', 'Perspective projection: field of view in s0, aspect in s1'),
]}
BINDING=[dict(what='Broforce texture upload trace and null allocation fallback',now='build',goal='build',purpose='diagnostics',why='Unity upload ring and read request field offsets are specific to this build.'),
         dict(what='Broforce picture in the screen\'s shape (DM_ASPECT)',now='build',goal='build',purpose='rendering',why='The function that returns the Unity player\'s render size and the camera\'s projection are found by address in this build.')]
