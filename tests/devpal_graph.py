#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Preserve complete native PAL contracts while changing their source model."""
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
import devcompile
from devlang import catalog
from defects import fuses

# Physical input pins and views, output pins and storage functions, then
# complete JEDEC bit hashes from the established compiler interface. These
# fixtures predate the graph migration and cover both literal phases and
# two-input covers. None marks a deliberately overflowing sum.
PROFILES = {'p10p8v': ([[2, ''], [1, '']],
            [[19, '', False], [18, '', False], [17, '', False]],
            ['3d5ac23fe609b0051b36afc142bd5f5448aa5612cdc0e68c1ef1bfe81daa6224',
             '9de89a8ae3efe881535e0171c479359f70b15fab9be7e3bc1c7c47f6b79753d6',
             '9e88533863c97f8d7cfcfb8569d1ec792cf371212aeaabcb5f0fd31ccb299a61',
             '4c138bc26368ca824f98813f7648a7319aecddb43349a9f08a2229260cadf88e',
             '4264ea0dc0b5f510cd2fd3b7341e25dcb416bed5cb395e6f082d2b0d9c60e001']),
 'p1012c4': ([[1, ''], [23, '']],
             [[21, '', True], [20, '', False], [5, '', False]],
             ['34d72d64f24f6a5ac0a188d2d255bf0d51a8c1fc71e14bd95253d3eb6083581f',
              'f81880a17a732aabe8fba7b228ef72285f7044f9899b6af564c68f87d782f093',
              '4d91af96e3319cc9d9038c6af00629f32070ac92650ef564514d14e8ba3b1a83',
              'a085b646d3339e3338b5218280e182a2917c7ed88ef2fe0574b3baafeed4620a',
              '64a4c4d152de39ea314c9c24bb86fc9354a8c58040f23640cdd8012bd6681977']),
 'p1020eg8': ([[9, ''], [10, '']],
              [[4, '', False], [21, '', False], [5, '', False]],
              ['a3e2d22f5cee9a41726697a18ab8eef5d3c4ad4a97121f5c47ce288446e5c9d8',
               '3547afc2797027e7238c7b62d7586254800e42a8c386bd7ba5bae52b61080dd9',
               'e122b9e6c4b31bd1474efffcf6c41cefb82f776f3137edfcbfdd2225f0400408',
               '15d0bd62c3ab100915ca03f3a2bba417497f37217cdcfff714c42329f741cdde',
               'c8239dcf9c51a00817d0e0617dc077de7f3ff92fc02dd314eef280766d54e208']),
 'p1020ev8': ([[9, ''], [10, '']],
              [[4, '', False], [21, '', False], [5, '', False]],
              ['a3e2d22f5cee9a41726697a18ab8eef5d3c4ad4a97121f5c47ce288446e5c9d8',
               '3547afc2797027e7238c7b62d7586254800e42a8c386bd7ba5bae52b61080dd9',
               'e122b9e6c4b31bd1474efffcf6c41cefb82f776f3137edfcbfdd2225f0400408',
               '15d0bd62c3ab100915ca03f3a2bba417497f37217cdcfff714c42329f741cdde',
               'c8239dcf9c51a00817d0e0617dc077de7f3ff92fc02dd314eef280766d54e208']),
 'p1020rp4': ([[1, ''], [27, '']],
              [[24, '.d', False], [6, '.d', False], [22, '.d', False]],
              ['893906b120572a77d24c3e06610db6ef0ca4fdff7425cdd0b6c8eb969edb925e',
               'ebe5f8f2a1e84b3820c69f50a248d3c94da62cf0b2aa5ff93a512b60f4fb7f84',
               '5ab34dba46b04508d17a31b89cd872350164fab081d8c6fb57215fc6afee84c7',
               '09adab50bffda6a16ecf5ccd5f12f5fb6929c58d4053441afb692e1300be44d2',
               '056d13cfcf88808cfa8425beb46276897642d9ed0c0caed331634c33ee80ad12']),
 'p1020eg8lcc': ([[11, ''], [12, '']],
                 [[5, '', False], [25, '', False], [6, '', False]],
                 ['a3e2d22f5cee9a41726697a18ab8eef5d3c4ad4a97121f5c47ce288446e5c9d8',
                  '3547afc2797027e7238c7b62d7586254800e42a8c386bd7ba5bae52b61080dd9',
                  'e122b9e6c4b31bd1474efffcf6c41cefb82f776f3137edfcbfdd2225f0400408',
                  '15d0bd62c3ab100915ca03f3a2bba417497f37217cdcfff714c42329f741cdde',
                  'c8239dcf9c51a00817d0e0617dc077de7f3ff92fc02dd314eef280766d54e208']),
 'p1020ev8lcc': ([[11, ''], [12, '']],
                 [[5, '', False], [25, '', False], [6, '', False]],
                 ['a3e2d22f5cee9a41726697a18ab8eef5d3c4ad4a97121f5c47ce288446e5c9d8',
                  '3547afc2797027e7238c7b62d7586254800e42a8c386bd7ba5bae52b61080dd9',
                  'e122b9e6c4b31bd1474efffcf6c41cefb82f776f3137edfcbfdd2225f0400408',
                  '15d0bd62c3ab100915ca03f3a2bba417497f37217cdcfff714c42329f741cdde',
                  'c8239dcf9c51a00817d0e0617dc077de7f3ff92fc02dd314eef280766d54e208']),
 'p12p6v': ([[2, ''], [1, '']],
            [[18, '', False], [17, '', False], [16, '', False]],
            ['22d0eba53e9750d041bc542c29add0c02255633d132e1f7a4fc77221b6d65211',
             '72d7df459accea3c456a849cd2766898fb9a5c94716e15ac1bdf77ecaaf5d55e',
             'afe16c83e9e7b221121410b22883f4347ac0ea04d1dc1b504937ca97e49cd52e',
             'a75f32b23ba8cbd4bf7ffbe4fbb55b7f103c9d8bdcc8e87b58134e8c5018b2dc',
             '5697df4775821746a8fd41056f20cc22a4a66d459cda82118dceeffefb3108a2']),
 'p14p4v': ([[1, ''], [2, '']],
            [[17, '', False], [16, '', False], [15, '', False]],
            ['552772dde333593b9171decff2449d226e0c02436c6a0449b0d968b4aa3b189a',
             'c14d109f9e897be5fa72a959d66bdf98ce5cdcdd5acf04538eaa32c8b0e72703',
             '9f7f78c07615ba9fb543e129fe443bbce2baee02abd3be4748f7fa2dfb62abe6',
             '85e9bfc7b9ffee2dc92ed1750adb863cb681940c92c2a20ceb50179135477602',
             '3637ec36e353e0438b62b5f25bdab26077a5e5bd9f3b6bcf0aca62e6c65b4a36']),
 'p16p2v': ([[1, ''], [2, '']],
            [[16, '', False], [15, '', False]],
            ['1bdd7ad85d5a3fd79e99bf0855c8f824f40160b465e67c8b06dadf2fb3d91a5d',
             '3d7a731fbc522466d4300fe090e74457fd1208f1af59b2fb5556092c6b9cb40d',
             'e281ccba29ca8e825d882b8d83f17683dcc629d869ed7cb08d3e5278cc89ec1a',
             'ed2fbc4027d1d6a3cc0dafdf9dc969c999bf2591a7538bd628736c6385406fa5',
             'd676e306b8c94c6ee01ed93ad97f25e2c530672e5a804c1e4fe8e20784f9617a']),
 'p16p8v': ([[1, ''], [2, '']],
            [[19, '', False], [18, '', False], [17, '', False]],
            ['02811baaf2616fab721c20c9f5d9543007edb46b33d78ce080b17d941e3731ef',
             'c4ee2791e395f4d2c0f3d6eeeafc673ca3a96c1c51eb97ea15d9fbe27fc1beec',
             '994ea3846c85b2c6a57e032964126c41f98d293b256e62d57398fad6407d472c',
             'eb3caac3ebdf4844770b4a4cb433d0ba657a56e7c40b7caf593f87735fa0761c',
             '56631cbdfcdeccf1dea356856aaee077bfd206b00a8497c487f2d560cc1d5bfc']),
 'p16rp4v': ([[2, ''], [3, '']],
             [[19, '', False], [18, '', False], [13, '', False]],
             ['24ea108a728bb656e0fee733424754a316872706b537056a2d2ac346cb085ae5',
              '68c9114b29fe61a62e54c12ffaad1ae4f7ddc50417fa2de46dc1c83dbd2d3873',
              '1fe545c2116c48f54c3aa09bc759ab9459b9f4f76fe868ad09a45ca9153cd308',
              'ab59fbfc0aaa4a2c77202deb3f1caa79d35d578d3fa30252febef5b275412949',
              '42a4735fc803f79b95e2f27f1c7f2be7ac603f406241d96168846321878fff99']),
 'p16rp6v': ([[2, ''], [3, '']],
             [[19, '', False], [12, '', False], [18, '.d', False]],
             ['040f045d7c51287f906e8fb5a20846ce6a4664729bd884a09f607257f064bf05',
              'da438b09a0cd0481fd16e63efa8cac6ad0f6973e2f461fc331741b114def74af',
              '8e2f8225c1c2a06659abce9a4fe21d9c42b129ff7076e004f651e91d9058dfbb',
              'e55d9536d0a66e55d553d955d6fb2d9ce67a0642704baff9f1d2e0e5588b0e17',
              'd58f193137effb7b2222d77f11548d765feb4b41279a36d44d532ba4ddc476bd']),
 'p16rp8v': ([[2, ''], [3, '']],
             [[19, '.d', False], [18, '.d', False], [17, '.d', False]],
             ['b75cd688ce39fa80374671302e7430cca3522dc5210b57c981c0eb54ff943f28',
              'f909d7729c339621f8e3e0f54b922a2e5c309d7d0aaf020104f0b6ad193c932c',
              'c004847b3cdbacc1b4c1dc0df632478eec8f619f1ff5953cb3e6cfbb1fa74c89',
              '3a869ead1b2661495af1c6cbc8edd2fba0cfe5e2442f1d541d566550a971ee6d',
              '34496fbeefcfe97473c08a85cbbd0cb982a2b54f843823228ff724d2643bbd9b']),
 'p22v10s': ([[2, ''], [3, '']],
             [[23, '', False], [22, '', False], [21, '', False]],
             ['45dc67c0bd906f3a8e70439b058b318caaaef726c41d5b8b07171c955940e5b0',
              '447968e08aa5e84a72571b1a98232c9b95841117f2a3d3b5fd1cd5c756a1c198',
              'ee7ec3dc3047e9f3f785d3e53629115aeb8f035b7df2ccc51e2cc91ebb0def8d',
              'ede310fbd7c5124e73d5c1c13c277f5d95942062eff2dc5318a963f7dd6eee15',
              'be6adda9e38ba06f5ba0f918d60ff21d2a0b5df095892b1125c59d96dbf484f3']),
 'p22v10slcc': ([[3, ''], [4, '']],
                [[27, '', False], [26, '', False], [25, '', False]],
                ['45dc67c0bd906f3a8e70439b058b318caaaef726c41d5b8b07171c955940e5b0',
                 '447968e08aa5e84a72571b1a98232c9b95841117f2a3d3b5fd1cd5c756a1c198',
                 'ee7ec3dc3047e9f3f785d3e53629115aeb8f035b7df2ccc51e2cc91ebb0def8d',
                 'ede310fbd7c5124e73d5c1c13c277f5d95942062eff2dc5318a963f7dd6eee15',
                 'be6adda9e38ba06f5ba0f918d60ff21d2a0b5df095892b1125c59d96dbf484f3']),
 'p22v10tlcc': ([[2, ''], [3, '']],
                [[4, '', False], [25, '', False], [5, '', False]],
                ['79dbcf70c40a6454a3c4ead0111d42518347b6f25ec53170b18237782f88c036',
                 'c376ad36cda63726e51be91bba1d959df1ea4d278212841a028a83dd3b185c0c',
                 'd3b1e721b6adc1537368d5324cdb814820de950c398100c2dd90b2a4371a47a6',
                 'c46879433a2a42a36074a1800f31e59d508c69c70764866565789fecd58f1433',
                 '5327b0ceab7c00098c1819ab5dbdea14d13f4856fef930f8cf2a68abd8fae762']),
 'p23sv8': ([[2, ''], [3, '']],
            [[19, '', False], [18, '', False], [17, '', False]],
            ['de366adff840fb9df24c42ca0d54fc82fe9ce9e6b08f6eb1f0910528cba0cdb0',
             '76ceec0d32a9140d69d4f3ec389ad4893dfb384d5b1baf4e09f68937c9860013',
             'b864a8dd0f1097180be6f70e9c4020542fb80bedf456ad07ba7b5e2dd94b60ba',
             '7a02058df89e7aaf223399647409356e42437f8e949e8ba3b44e5ecfc246bb30',
             'd48cde89172e1da20791b20ad0d40d7255b3a292e7e8a5bf67cac88e3743da40']),
 'p29m16': ([[2, ''], [14, '']],
            [[3, '', False], [22, '', False], [4, '', False]],
            ['75470531685027363d14e1b4bceeb5d46d1e662d553d3ed35cac40e926bb8ffb',
             'c2fc51337043f23633394d96a937ef9d010b97148bd3bed191eedb64f55dfaff',
             '5a938a1f93a8474027afc8666ed2c0f445ba629274449b7ce096d1eeb4f79126',
             'b2a0e356811fbb8c2fb83437eae7fc19cc9b26ff4cecd0f1abcda144ed3cfafc',
             '5d72f1b30325e4d48a7e402d5f9e0d8b2f67079a45412a79f97701e1a1cb972c']),
 'p29ma16': ([[2, ''], [13, '']],
             [[3, '', False], [22, '', False], [4, '', False]],
             ['65eb8072e9e13c97033206fe41f944565f020f33780446af5892103855cca110',
              '2164eea9f3268f99367802c2f3156447907cd2d07bceb9f9f3139a718b0684ef',
              'f3b28a7593e786d33d7a75058538c43b142d514ec7dc1839d405e9b12092e463',
              'a781eca4e7faf71f3f50fc83bc6641e9c6b950ed01cbc2f12b979e1cca66c68b',
              'dbafdbdc6fb65d4a5819a49027d5687162ae496176bb0c7279565a81912e3866']),
 'p29m16lcc': ([[3, ''], [17, '']],
               [[4, '', False], [26, '', False], [5, '', False]],
               ['75470531685027363d14e1b4bceeb5d46d1e662d553d3ed35cac40e926bb8ffb',
                'c2fc51337043f23633394d96a937ef9d010b97148bd3bed191eedb64f55dfaff',
                '5a938a1f93a8474027afc8666ed2c0f445ba629274449b7ce096d1eeb4f79126',
                'b2a0e356811fbb8c2fb83437eae7fc19cc9b26ff4cecd0f1abcda144ed3cfafc',
                '5d72f1b30325e4d48a7e402d5f9e0d8b2f67079a45412a79f97701e1a1cb972c']),
 'p29ma16lcc': ([[3, ''], [16, '']],
                [[4, '', False], [26, '', False], [5, '', False]],
                ['65eb8072e9e13c97033206fe41f944565f020f33780446af5892103855cca110',
                 '2164eea9f3268f99367802c2f3156447907cd2d07bceb9f9f3139a718b0684ef',
                 'f3b28a7593e786d33d7a75058538c43b142d514ec7dc1839d405e9b12092e463',
                 'a781eca4e7faf71f3f50fc83bc6641e9c6b950ed01cbc2f12b979e1cca66c68b',
                 'dbafdbdc6fb65d4a5819a49027d5687162ae496176bb0c7279565a81912e3866']),
 'p7c330': ([[3, '.dq'], [4, '.dq']],
            [[28, '.d', True], [27, '.d', True], [26, '.d', True]],
            ['163bbbcd5a146495b2c7d4e3392701e4bebc126e5242bbd9758cd54b07be84c8',
             'cba82d0def4e5f857e7c5959dd102159db0649762f022c5ef524a70492f80f01',
             '6bef206d8c3d0792678d90777a7e3c8119eb9274b651574fb14377d1cedec799',
             'c42298c88fcb572831869c644f5ca30c4ae7cfc5b8719660d72a62cb56e784c5',
             '663999a42760d6da2e42c98ed259b6198d6b63dceb11bd92daa434ac3f150abe']),
 'p7c331': ([[1, ''], [2, '']],
            [[28, '.d', True], [27, '.d', True], [26, '.d', True]],
            ['c9d6988ebe34903fb979a64a14e3620f9a058c76085131e3ec0feede5b6c98ec',
             '8782101ff51004e61e2d012f2a85c6d1ffe33a6ab37b40fcc8b75a7034cb8927',
             '06337d078fbe4b7599cc109152b2772bd0a5791bcb0f06b90a3abb2be21ac953',
             '38e091fea79797fcfa6c701a44348d954bf0f6a3c9ab565196c3f5460f5e3039',
             'a7d0340ca32153a1a3d2aed21f8e66cb09ff2d250eb0fad74161bae0bae99113']),
 'p7c332': ([[1, '.dq'], [2, '.dq']],
            [[28, '', True], [27, '', True], [26, '', True]],
            ['faaccc819d88d9510d38e9e0cc363ff388ddf03640d86fb129d3d920d3f28408',
             '69642085ad021303550ea928daa1622af4ed4e83faba5c8239a3e01327a48386',
             'c62096b5c28b38f9a9813d2c2da444d403f820e28314e8e96fe2e645fce8ee85',
             '8613c3e330023bcb13b7b074779465273dbeb44a2db64f6df8284ab84e5aab6d',
             'b2d2275632dff566ff6d5da630d1c831bcf0314d23cf2778615310594f476fb4']),
 'p7c335': ([[3, '.dq'], [4, '.dq']],
            [[28, '.d', True], [27, '.d', True], [26, '.d', True]],
            ['163bbbcd5a146495b2c7d4e3392701e4bebc126e5242bbd9758cd54b07be84c8',
             'cba82d0def4e5f857e7c5959dd102159db0649762f022c5ef524a70492f80f01',
             '6bef206d8c3d0792678d90777a7e3c8119eb9274b651574fb14377d1cedec799',
             'c42298c88fcb572831869c644f5ca30c4ae7cfc5b8719660d72a62cb56e784c5',
             '663999a42760d6da2e42c98ed259b6198d6b63dceb11bd92daa434ac3f150abe']),
 'p7b336': ([[1, '.dq'], [2, '.dq']],
            [[27, '', True], [26, '', True], [25, '', True]],
            ['a2d62bf6472e571f4e1abf92ecea142b9885e0824775328fd9a399d6fd2dde5c',
             'fd844833e29c5e9b6e0073181be941deb4b8ed5190e08a0d2871281ae67bf833',
             None,
             'afb394a350b5437bcba804dbf7abc6cddf3e3d2654c156ddd735efb74af2bc85',
             None]),
 'p7b337': ([[1, '.dq'], [2, '.dq']],
            [[27, '', True], [26, '', True], [25, '', True]],
            ['abf20b939f0ecb29c4afce6d12ae74b67152db27d66a23cd53f4161f49f53a8c',
             'da5995fab960c36a9383a3cb1e601564be12876b986f2e3d9f3f3eef3feb4600',
             '8210ee61b422519fa7517574e4e4d17f735473bf90e6bea42b5465ffb326b836',
             'fa29755bbe07dcd4afcb804c776f6a877d422414e70da20e2f5f25aaefdc35f3',
             'd3500765fecba0d598cb1479f09d0379a4d20d087968a6c8055bc723ffdd20ca']),
 'p7b338': ([[1, ''], [2, '']],
            [[27, '.l', True], [26, '.l', True], [25, '.l', True]],
            ['a2d62bf6472e571f4e1abf92ecea142b9885e0824775328fd9a399d6fd2dde5c',
             'fd844833e29c5e9b6e0073181be941deb4b8ed5190e08a0d2871281ae67bf833',
             None,
             'afb394a350b5437bcba804dbf7abc6cddf3e3d2654c156ddd735efb74af2bc85',
             None]),
 'p7b339': ([[1, ''], [2, '']],
            [[27, '.l', True], [26, '.l', True], [25, '.l', True]],
            ['abf20b939f0ecb29c4afce6d12ae74b67152db27d66a23cd53f4161f49f53a8c',
             'da5995fab960c36a9383a3cb1e601564be12876b986f2e3d9f3f3eef3feb4600',
             '8210ee61b422519fa7517574e4e4d17f735473bf90e6bea42b5465ffb326b836',
             'fa29755bbe07dcd4afcb804c776f6a877d422414e70da20e2f5f25aaefdc35f3',
             'd3500765fecba0d598cb1479f09d0379a4d20d087968a6c8055bc723ffdd20ca'])}

EXPRESSIONS = ('a', '!a', 'a # b', 'a & b', 'a $ b')
NAMES = set(PROFILES)
# The generated image adds one reviewed record to the archival image
# (devp7c335 audits it); both compile every profile to the same maps.
REVIEWED = {'p7c335'}


def source(name, inputs, outputs, expression):
    body = f'Name test;Device {name};Pin {inputs[0][0]}=a;Pin {inputs[1][0]}=b;'
    expression = expression.replace('a', 'a' + inputs[0][1]).replace('b', 'b' + inputs[1][1])
    for i, (pin, extension, negative) in enumerate(outputs):
        body += f'Pin {pin}={"!" if negative else ""}q{i};q{i}{extension}={expression};'
    return body.replace(';', ';\n')


def main():
    bindir = Path(sys.argv[1]).resolve()
    library = bindir.parent / 'share/fusecraft/fusecraft.dl'
    manifest = json.loads((ROOT / 'devices/manifest.json').read_text())
    originals = {e['name']: e for e in catalog.entries(
        devcompile.compile_directory(ROOT / 'devices', sorted(NAMES), hardware=False))}
    generated = {}
    for family in manifest['hardware']:
        names = NAMES.intersection(family['devices'])
        if not names:
            continue
        path = ROOT / 'devices' / family['file']
        for entry in catalog.entries(devcompile.compile_text(path.read_text(), str(path), names)):
            assert entry['name'] not in generated
            generated[entry['name']] = entry
    assert set(generated) == NAMES
    installed = {e['name']: e for e in catalog.entries(library.read_bytes())}
    assert len(NAMES) == 30
    for name in NAMES:
        assert (generated[name]['image'] == originals[name]['image']) == (name not in REVIEWED), name
        assert installed[name]['image'] == generated[name]['image'], name
    env = dict(os.environ, FUSECRAFT_SHARE=str(library.parent))
    env.pop('LIBCUPL', None)
    checks = maps = overflows = 0
    with tempfile.TemporaryDirectory(prefix='devpal-graph-') as temp:
        root = Path(temp)
        archive, standalone = root / 'archive.dl', root / 'standalone.dl'
        archive.write_bytes(catalog.pack_library(list(originals.values())))
        standalone.write_bytes(catalog.pack_library(list(generated.values())))

        def run(tool, args, work, expected=0):
            nonlocal checks
            suffix = '.exe' if os.name == 'nt' else ''
            result = subprocess.run([str(bindir / (tool + suffix)), *map(str, args)],
                                    cwd=work, env=env, capture_output=True, text=True, timeout=30)
            checks += 1
            assert result.returncode == expected, (work.name, tool, args, result.stdout, result.stderr)
            return result.stdout + result.stderr

        for name, (inputs, outputs, hashes) in PROFILES.items():
            work = root / name
            work.mkdir()
            assert len(set(h for h in hashes if h)) >= 3, name
            images = []
            for selected in (archive, standalone, library):
                path = work / 'loaded.image'
                run('devlib_read_test', [selected, name, path], work)
                images.append(path.read_bytes())
            assert images[1] == images[2] and (images[0] == images[1]) == (name not in REVIEWED), name
            for expression, expected in zip(EXPRESSIONS, hashes):
                (work / 'test.pld').write_text(source(name, inputs, outputs, expression))
                for selected in (archive, standalone, library):
                    jedec = work / 'test.jed'
                    jedec.unlink(missing_ok=True)
                    text = run('cupl', ['-jam0', '-u', selected, 'test.pld'], work,
                               0 if expected else 1)
                    if expected:
                        assert hashlib.sha256(bytes(fuses(jedec))).hexdigest() == expected, (name, expression)
                        assert (work / 'test.abs').is_file()
                        maps += 1
                    else:
                        assert 'product terms' in text.lower() and not jedec.exists(), (name, expression)
                        overflows += 1
    print(f'PASS: {len(NAMES)} native PAL graphs, {len(NAMES - REVIEWED)} exact images, '
          f'{maps} complete maps, '
          f'{overflows} capacity rejections and {checks} native reader/compiler checks')


if __name__ == '__main__':
    main()
