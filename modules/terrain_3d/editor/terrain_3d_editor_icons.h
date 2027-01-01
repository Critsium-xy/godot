#pragma once

#include "core/io/image.h"
#include "core/templates/hash_map.h"
#include "editor/themes/editor_scale.h"
#include "scene/resources/image_texture.h"

class Terrain3DEditorIcons {
public:
	static HashMap<String, Ref<ImageTexture>> &_get_cache();
	static void clear_cache();

	static Ref<ImageTexture> get_icon(const String &p_name) {
		HashMap<String, Ref<ImageTexture>> &cache = _get_cache();
		if (cache.has(p_name)) {
			return cache[p_name];
		}
		const char *svg = _get_svg(p_name);
		if (!svg) {
			return Ref<ImageTexture>();
		}
		Ref<Image> img;
		img.instantiate();
		Error err = img->load_svg_from_string(String::utf8(svg), EDSCALE);
		if (err != OK || img->is_empty()) {
			return Ref<ImageTexture>();
		}
		Ref<ImageTexture> tex = ImageTexture::create_from_image(img);
		cache[p_name] = tex;
		return tex;
	}

private:
	static const char *_get_svg(const String &p_name) {
		if (p_name == "autoshader") {
			return R"T3DSVG(<?xml version="1.0" encoding="UTF-8" standalone="no"?>
<svg
   height="16"
   viewBox="0 0 16 16"
   width="16"
   version="1.1"
   id="svg3088"
   sodipodi:docname="icon_terrain_material.svg"
   inkscape:version="1.2.2 (732a01da63, 2022-12-09)"
   xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape"
   xmlns:sodipodi="http://sodipodi.sourceforge.net/DTD/sodipodi-0.dtd"
   xmlns:xlink="http://www.w3.org/1999/xlink"
   xmlns="http://www.w3.org/2000/svg"
   xmlns:svg="http://www.w3.org/2000/svg">
  <defs
     id="defs3092">
    <linearGradient
       id="linearGradient7208"
       gradientUnits="userSpaceOnUse"
       x1="8.3533525"
       x2="8.3533525"
       y1="8.3028736"
       y2="12.261972">
      <stop
         offset="0.07497349"
         stop-color="#5fb2ff"
         id="stop7204"
         style="stop-color:#ffd4d4;stop-opacity:1;" />
      <stop
         offset="0.63987136"
         stop-color="#5fb2ff"
         id="stop7210"
         style="stop-color:#e69971;stop-opacity:1;" />
      <stop
         offset="1"
         stop-color="#a2d2ff"
         id="stop7206"
         style="stop-color:#88fc7f;stop-opacity:1;" />
    </linearGradient>
    <linearGradient
       id="linearGradient7200"
       gradientUnits="userSpaceOnUse"
       x1="8.3533525"
       x2="8.3533525"
       y1="8.3028736"
       y2="12.261972">
      <stop
         offset="0.0442211"
         stop-color="#5fb2ff"
         id="stop7186"
         style="stop-color:#ff4545;stop-opacity:1;" />
      <stop
         offset="0.1382958"
         stop-color="#5fb2ff"
         id="stop7188"
         style="stop-color:#ffe345;stop-opacity:1;" />
      <stop
         offset="0.32638258"
         stop-color="#5fb2ff"
         id="stop7190"
         style="stop-color:#80ff45;stop-opacity:1;" />
      <stop
         offset="0.5233199"
         stop-color="#5fb2ff"
         id="stop7192"
         style="stop-color:#45ffa2;stop-opacity:1;" />
      <stop
         offset="0.69092047"
         stop-color="#5fb2ff"
         id="stop7194"
         style="stop-color:#45d7ff;stop-opacity:1;" />
      <stop
         offset="0.85671425"
         stop-color="#5fb2ff"
         id="stop7196"
         style="stop-color:#8045ff;stop-opacity:1;" />
      <stop
         offset="1"
         stop-color="#a2d2ff"
         id="stop7198"
         style="stop-color:#ff4596;stop-opacity:1;" />
    </linearGradient>
    <linearGradient
       id="a-78"
       gradientUnits="userSpaceOnUse"
       x1="8.3533525"
       x2="8.3533525"
       y1="8.3028736"
       y2="12.261972">
      <stop
         offset="0.04827991"
         stop-color="#5fb2ff"
         id="stop974"
         style="stop-color:#ff4545;stop-opacity:1;" />
      <stop
         offset="0.1382958"
         stop-color="#5fb2ff"
         id="stop6790"
         style="stop-color:#ffe345;stop-opacity:1;" />
      <stop
         offset="0.32638258"
         stop-color="#5fb2ff"
         id="stop6861"
         style="stop-color:#80ff45;stop-opacity:1;" />
      <stop
         offset="0.5233199"
         stop-color="#5fb2ff"
         id="stop6932"
         style="stop-color:#45ffa2;stop-opacity:1;" />
      <stop
         offset="0.69092047"
         stop-color="#5fb2ff"
         id="stop6934"
         style="stop-color:#45d7ff;stop-opacity:1;" />
      <stop
         offset="0.85671425"
         stop-color="#5fb2ff"
         id="stop6936"
         style="stop-color:#8045ff;stop-opacity:1;" />
      <stop
         offset="1"
         stop-color="#a2d2ff"
         id="stop28-9"
         style="stop-color:#ff4596;stop-opacity:1;" />
    </linearGradient>
    <linearGradient
       id="linearGradient986"
       gradientUnits="userSpaceOnUse"
       x1="8.3533525"
       x2="8.3533525"
       y1="8.3028736"
       y2="12.261972">
      <stop
         offset="0.33542365"
         stop-color="#5fb2ff"
         id="stop982"
         style="stop-color:#ffa7a7;stop-opacity:1;" />
      <stop
         offset="1"
         stop-color="#a2d2ff"
         id="stop984"
         style="stop-color:#fc7f7f;stop-opacity:1;" />
    </linearGradient>
    <linearGradient
       inkscape:collect="always"
       xlink:href="#linearGradient7208"
       id="linearGradient7167"
       x1="-11.46914"
       y1="2.1907859"
       x2="-11.460287"
       y2="13.545624"
       gradientUnits="userSpaceOnUse"
       gradientTransform="translate(19.493797)" />
    <linearGradient
       inkscape:collect="always"
       xlink:href="#linearGradient7208"
       id="linearGradient7202"
       x1="-14.857841"
       y1="4.9543786"
       x2="-14.958795"
       y2="12.934526"
       gradientUnits="userSpaceOnUse"
       gradientTransform="translate(19.493797)" />
  </defs>
  <sodipodi:namedview
     id="namedview3090"
     pagecolor="#505050"
     bordercolor="#eeeeee"
     borderopacity="1"
     inkscape:showpageshadow="0"
     inkscape:pageopacity="0"
     inkscape:pagecheckerboard="0"
     inkscape:deskcolor="#505050"
     showgrid="false"
     inkscape:zoom="12.59375"
     inkscape:cx="-7.5037221"
     inkscape:cy="12.466501"
     inkscape:window-width="1920"
     inkscape:window-height="1009"
     inkscape:window-x="-8"
     inkscape:window-y="-8"
     inkscape:window-maximized="1"
     inkscape:current-layer="svg3088" />
  <path
     id="path31"
     style="fill:url(#linearGradient7167);fill-opacity:1;stroke-width:1.11229"
     d="m 8.0074686,1.7910156 c -1.368915,0.09588 -1.692429,3.8264137 -2.822266,3.7910156 -1.977176,-0.061946 -2.315719,3.0789623 -3.148437,4.6777348 L 0.20278059,11.044922 7.9898906,14.380859 15.775047,11.044922 13.997703,10.283203 C 13.467188,8.6236354 13.491849,7.2829163 12.616843,6.2304688 11.823643,5.2764167 11.444597,3.7773719 8.6637186,1.9941406 8.4200366,1.8378802 8.2030276,1.7773185 8.0074686,1.7910156 Z" />
  <path
     d="m 1.6979896,10.77748 c 1.112295,-1.282509 1.320286,-5.8794797 3.544055,-5.8098075 4.6412106,4.5094283 2.498421,3.8179938 4.057225,7.7556465 -3.217392,0.01725 -3.237576,-1.158088 -7.60128,-1.945839 z"
     fill="url(#a)"
     id="path978"
     style="fill:url(#linearGradient7202);fill-opacity:1;stroke-width:1.19437"
     sodipodi:nodetypes="cccc" />
</svg>)T3DSVG";
		}
		if (p_name == "color_paint") {
			return R"T3DSVG(<?xml version="1.0" encoding="UTF-8" standalone="no"?>
<svg
   width="16"
   height="16"
   version="1.1"
   viewBox="0 0 16 16"
   id="svg2"
   inkscape:version="1.2.2 (732a01da63, 2022-12-09)"
   sodipodi:docname="icon_color.svg"
   xml:space="preserve"
   xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape"
   xmlns:sodipodi="http://sodipodi.sourceforge.net/DTD/sodipodi-0.dtd"
   xmlns:xlink="http://www.w3.org/1999/xlink"
   xmlns="http://www.w3.org/2000/svg"
   xmlns:svg="http://www.w3.org/2000/svg"
   xmlns:rdf="http://www.w3.org/1999/02/22-rdf-syntax-ns#"
   xmlns:cc="http://creativecommons.org/ns#"
   xmlns:dc="http://purl.org/dc/elements/1.1/"><metadata
     id="metadata12"><rdf:RDF><cc:Work
         rdf:about=""><dc:format>image/svg+xml</dc:format><dc:type
           rdf:resource="http://purl.org/dc/dcmitype/StillImage" /></cc:Work></rdf:RDF></metadata><defs
     id="defs10"><linearGradient
       inkscape:collect="always"
       id="linearGradient40333"><stop
         style="stop-color:#fc7f7f;stop-opacity:1;"
         offset="0"
         id="stop40329" /><stop
         style="stop-color:#7fb0bd;stop-opacity:1;"
         offset="0.50160772"
         id="stop40337" /><stop
         style="stop-color:#7ffc7f;stop-opacity:1;"
         offset="1"
         id="stop40331" /></linearGradient><inkscape:path-effect
       effect="spiro"
       id="path-effect8712"
       is_visible="true"
       lpeversion="1" /><inkscape:path-effect
       effect="powerstroke"
       id="path-effect8643"
       is_visible="true"
       lpeversion="1"
       offset_points="0.86174895,0.26516503"
       not_jump="true"
       sort_points="true"
       interpolator_type="CentripetalCatmullRom"
       interpolator_beta="0.75"
       start_linecap_type="round"
       linejoin_type="spiro"
       miter_limit="4"
       scale_width="1"
       end_linecap_type="round" /><inkscape:path-effect
       effect="simplify"
       id="path-effect8641"
       is_visible="true"
       lpeversion="1"
       steps="1"
       threshold="0.0028332064"
       smooth_angles="0"
       helper_size="0"
       simplify_individual_paths="false"
       simplify_just_coalesce="false"
       step="1" /><inkscape:path-effect
       effect="spiro"
       id="path-effect5927"
       is_visible="true"
       lpeversion="1" /><inkscape:path-effect
       effect="spiro"
       id="path-effect5921"
       is_visible="true"
       lpeversion="1" /><inkscape:path-effect
       effect="spiro"
       id="path-effect5163"
       is_visible="true"
       lpeversion="1" /><inkscape:path-effect
       effect="spiro"
       id="path-effect4431"
       is_visible="true"
       lpeversion="1" /><inkscape:path-effect
       effect="spiro"
       id="path-effect4425"
       is_visible="true"
       lpeversion="1" /><inkscape:path-effect
       effect="spiro"
       id="path-effect4419"
       is_visible="true"
       lpeversion="1" /><inkscape:path-effect
       effect="spiro"
       id="path-effect4413"
       is_visible="true"
       lpeversion="1" /><inkscape:path-effect
       effect="spiro"
       id="path-effect4407"
       is_visible="true"
       lpeversion="1" /><inkscape:path-effect
       effect="spiro"
       id="path-effect4401"
       is_visible="true"
       lpeversion="1" /><inkscape:path-effect
       effect="spiro"
       id="path-effect4395"
       is_visible="true"
       lpeversion="1" /><inkscape:path-effect
       effect="spiro"
       id="path-effect4389"
       is_visible="true"
       lpeversion="1" /><inkscape:path-effect
       effect="spiro"
       id="path-effect2931"
       is_visible="true"
       lpeversion="1" /><inkscape:path-effect
       effect="spiro"
       id="path-effect2925"
       is_visible="true"
       lpeversion="1" /><inkscape:path-effect
       effect="spiro"
       id="path-effect3156"
       is_visible="true"
       lpeversion="1" /><inkscape:path-effect
       effect="spiro"
       id="path-effect4245"
       is_visible="true"
       lpeversion="1" /><inkscape:path-effect
       effect="spiro"
       id="path-effect4977"
       is_visible="true"
       lpeversion="1" /><inkscape:path-effect
       effect="spiro"
       id="path-effect3156-0"
       is_visible="true"
       lpeversion="1" /><linearGradient
       inkscape:collect="always"
       xlink:href="#linearGradient40333"
       id="linearGradient35201"
       x1="5.3624678"
       y1="3.5122564"
       x2="12.772088"
       y2="11.423013"
       gradientUnits="userSpaceOnUse" /></defs><sodipodi:namedview
     pagecolor="#ffffff"
     bordercolor="#666666"
     borderopacity="1"
     objecttolerance="10"
     gridtolerance="10"
     guidetolerance="10"
     inkscape:pageopacity="0"
     inkscape:pageshadow="2"
     inkscape:window-width="1920"
     inkscape:window-height="1009"
     id="namedview8"
     showgrid="false"
     inkscape:zoom="22.627418"
     inkscape:cx="7.5793003"
     inkscape:cy="9.4133584"
     inkscape:window-x="-8"
     inkscape:window-y="-8"
     inkscape:window-maximized="1"
     inkscape:current-layer="svg2"
     inkscape:object-paths="false"
     inkscape:snap-smooth-nodes="false"
     inkscape:object-nodes="true"
     inkscape:snap-grids="false"
     inkscape:snap-to-guides="true"
     inkscape:pagecheckerboard="0"
     inkscape:showpageshadow="0"
     inkscape:deskcolor="#d1d1d1"><inkscape:grid
       type="xygrid"
       id="grid4140" /></sodipodi:namedview><path
     fill="none"
     d="M -0.76108454,-0.19858458 H 16.761085 V 17.323585 H -0.76108454 Z"
     id="path34808"
     style="stroke-width:0.73009" /><path
     d="M 3.3537048,4.6462952 8,0 12.646295,4.6462952 c 4.13963,4.139681 1.207353,11.2167178 -4.6462951,11.2167178 -5.8536477,0 -8.78592555,-7.0770368 -4.6462951,-11.2167178 z"
     id="path34810"
     style="fill:url(#linearGradient35201);fill-opacity:1;stroke-width:0.73009"
     sodipodi:nodetypes="cccsc" /></svg>)T3DSVG";
		}
		if (p_name == "height_add") {
			return R"T3DSVG(<?xml version="1.0" encoding="utf-8"?>
<!-- Generator: Adobe Illustrator 16.0.3, SVG Export Plug-In . SVG Version: 6.00 Build 0)  -->
<!DOCTYPE svg PUBLIC "-//W3C//DTD SVG 1.1//EN" "http://www.w3.org/Graphics/SVG/1.1/DTD/svg11.dtd">
<svg version="1.1"
	 id="svg2" xmlns:dc="http://purl.org/dc/elements/1.1/" xmlns:cc="http://creativecommons.org/ns#" xmlns:rdf="http://www.w3.org/1999/02/22-rdf-syntax-ns#" xmlns:svg="http://www.w3.org/2000/svg" xmlns:sodipodi="http://sodipodi.sourceforge.net/DTD/sodipodi-0.dtd" xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape" sodipodi:docname="icon_height_add.svg" inkscape:version="1.2.2 (732a01da63, 2022-12-09)"
	 xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink" x="0px" y="0px" width="16px" height="16px"
	 viewBox="0 0 16 16" enable-background="new 0 0 16 16" xml:space="preserve">
<defs>
	
	<inkscape:path-effect  lpeversion="1" effect="spiro" is_visible="true" id="path-effect4977"></inkscape:path-effect>
	<inkscape:path-effect  lpeversion="1" effect="spiro" is_visible="true" id="path-effect4245"></inkscape:path-effect>
	<inkscape:path-effect  lpeversion="1" effect="spiro" is_visible="true" id="path-effect3156"></inkscape:path-effect>
	<inkscape:path-effect  lpeversion="1" effect="spiro" is_visible="true" id="path-effect2324"></inkscape:path-effect>
	
		<inkscape:path-effect  lpeversion="1" effect="powerstroke" is_visible="true" scale_width="1" miter_limit="4" linejoin_type="spiro" sort_points="true" not_jump="true" offset_points="0.76255776,0.35156248" id="path-effect2285" start_linecap_type="round" end_linecap_type="round" interpolator_type="CentripetalCatmullRom" interpolator_beta="0.75">
		</inkscape:path-effect>
	
		<inkscape:path-effect  lpeversion="1" effect="simplify" is_visible="true" step="1" helper_size="0" smooth_angles="0" threshold="0.0028332064" steps="1" id="path-effect2283" simplify_individual_paths="false" simplify_just_coalesce="false">
		</inkscape:path-effect>
</defs>
<sodipodi:namedview  inkscape:cy="12.81631" inkscape:cx="8.1096304" inkscape:zoom="22.627418" showgrid="false" guidetolerance="10" gridtolerance="10" objecttolerance="10" borderopacity="1" pagecolor="#ffffff" bordercolor="#666666" id="namedview8" inkscape:current-layer="path3154" inkscape:window-maximized="1" inkscape:window-y="-8" inkscape:window-x="-8" inkscape:object-nodes="true" inkscape:snap-grids="false" inkscape:window-height="1009" inkscape:window-width="1920" inkscape:pageshadow="2" inkscape:pageopacity="0" inkscape:object-paths="false" inkscape:snap-smooth-nodes="false" inkscape:snap-to-guides="true" inkscape:pagecheckerboard="0" inkscape:showpageshadow="0" inkscape:deskcolor="#d1d1d1" showguides="false">
	<inkscape:grid  type="xygrid" id="grid4140"></inkscape:grid>
</sodipodi:namedview>
<path fill="#FC7F7F" d="M15.203,9.736c-0.887-0.184-1.725-0.729-2.248-1.467c-0.525-0.739-0.82-1.83-1.424-2.988
	C11.229,4.7,10.833,4.103,10.26,3.613C9.678,3.116,8.924,2.751,8.064,2.732c-0.908-0.02-1.713,0.354-2.332,0.875
	C5.124,4.12,4.712,4.752,4.398,5.367c-0.624,1.225-0.924,2.378-1.49,3.139C2.425,9.154,1.684,9.641,0.895,9.82L0,9.979V16h16V9.9
	L15.203,9.736z M9,10.688v4H7v-4H4l4-5.25l4,5.25H9z"/>
</svg>)T3DSVG";
		}
		if (p_name == "height_div") {
			return R"T3DSVG(<?xml version="1.0" encoding="UTF-8" standalone="no"?>
<!-- Generator: Adobe Illustrator 16.0.3, SVG Export Plug-In . SVG Version: 6.00 Build 0)  -->

<svg
   version="1.1"
   id="svg2"
   inkscape:version="1.2.2 (732a01da63, 2022-12-09)"
   sodipodi:docname="icon_height_div.svg"
   x="0px"
   y="0px"
   width="16px"
   height="16px"
   viewBox="0 0 16 16"
   enable-background="new 0 0 16 16"
   xml:space="preserve"
   xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape"
   xmlns:sodipodi="http://sodipodi.sourceforge.net/DTD/sodipodi-0.dtd"
   xmlns="http://www.w3.org/2000/svg"
   xmlns:svg="http://www.w3.org/2000/svg">
<defs
   id="defs2033">
	
	<inkscape:path-effect
   id="path-effect6469"
   is_visible="true"
   effect="spiro"
   lpeversion="1" />
	<inkscape:path-effect
   id="path-effect6463"
   is_visible="true"
   effect="spiro"
   lpeversion="1" />
	<inkscape:path-effect
   id="path-effect4977"
   is_visible="true"
   effect="spiro"
   lpeversion="1" />
	<inkscape:path-effect
   id="path-effect4245"
   is_visible="true"
   effect="spiro"
   lpeversion="1" />
	<inkscape:path-effect
   id="path-effect3156"
   is_visible="true"
   effect="spiro"
   lpeversion="1" />
	<inkscape:path-effect
   id="path-effect2324"
   is_visible="true"
   effect="spiro"
   lpeversion="1" />
	
		<inkscape:path-effect
   offset_points="0.76255776,0.35156248"
   not_jump="true"
   sort_points="true"
   linejoin_type="spiro"
   miter_limit="4"
   scale_width="1"
   id="path-effect2285"
   is_visible="true"
   effect="powerstroke"
   lpeversion="1"
   interpolator_beta="0.75"
   interpolator_type="CentripetalCatmullRom"
   end_linecap_type="round"
   start_linecap_type="round">
		</inkscape:path-effect>
	
		<inkscape:path-effect
   steps="1"
   threshold="0.0028332064"
   smooth_angles="0"
   helper_size="0"
   step="1"
   id="path-effect2283"
   is_visible="true"
   effect="simplify"
   lpeversion="1"
   simplify_just_coalesce="false"
   simplify_individual_paths="false">
		</inkscape:path-effect>
<inkscape:path-effect
   lpeversion="1"
   effect="spiro"
   is_visible="true"
   id="path-effect4977-4" /><inkscape:path-effect
   lpeversion="1"
   effect="spiro"
   is_visible="true"
   id="path-effect4245-1" /><inkscape:path-effect
   lpeversion="1"
   effect="spiro"
   is_visible="true"
   id="path-effect3156-8" /><inkscape:path-effect
   lpeversion="1"
   effect="spiro"
   is_visible="true"
   id="path-effect2324-5" /><inkscape:path-effect
   lpeversion="1"
   effect="powerstroke"
   is_visible="true"
   scale_width="1"
   miter_limit="4"
   linejoin_type="spiro"
   sort_points="true"
   not_jump="true"
   offset_points="0.76255776,0.35156248"
   id="path-effect2285-9"
   start_linecap_type="round"
   end_linecap_type="round"
   interpolator_type="CentripetalCatmullRom"
   interpolator_beta="0.75">
		</inkscape:path-effect><inkscape:path-effect
   lpeversion="1"
   effect="simplify"
   is_visible="true"
   step="1"
   helper_size="0"
   smooth_angles="0"
   threshold="0.0028332064"
   steps="1"
   id="path-effect2283-2"
   simplify_individual_paths="false"
   simplify_just_coalesce="false">
		</inkscape:path-effect></defs>
<sodipodi:namedview
   showguides="false"
   bordercolor="#666666"
   pagecolor="#ffffff"
   borderopacity="1"
   objecttolerance="10"
   gridtolerance="10"
   guidetolerance="10"
   showgrid="false"
   inkscape:zoom="11.313709"
   inkscape:cx="3.4913396"
   inkscape:cy="13.788582"
   id="namedview8"
   inkscape:deskcolor="#d1d1d1"
   inkscape:showpageshadow="0"
   inkscape:pagecheckerboard="0"
   inkscape:snap-to-guides="true"
   inkscape:snap-smooth-nodes="false"
   inkscape:object-paths="false"
   inkscape:pageopacity="0"
   inkscape:pageshadow="2"
   inkscape:window-width="1920"
   inkscape:window-height="1009"
   inkscape:snap-grids="false"
   inkscape:object-nodes="true"
   inkscape:window-x="-8"
   inkscape:window-y="-8"
   inkscape:window-maximized="1"
   inkscape:current-layer="svg2">
	<inkscape:grid
   type="xygrid"
   id="grid4140" />
</sodipodi:namedview>
<path
   id="path4012"
   style="fill:#fc7f7f;fill-opacity:1;stroke-width:0.764771"
   d="M 1.5898438 3.2871094 C 1.0957748 3.280765 0.56716282 3.3249664 0 3.4257812 L 0 15.955078 L 16 15.955078 L 16 12.246094 C 10.09046 15.642843 7.1418918 10.840026 5.1035156 6.2128906 C 6.678498 7.1187996 6.5445981 7.3630122 8.4746094 9.703125 C 11.163354 13.034961 13.74668 11.801049 16 10.460938 L 16 8.2597656 C 8.6991041 14.580269 9.0008764 3.3822748 1.5898438 3.2871094 z " /><path
   id="path16308"
   sodipodi:nodetypes="sssscccccccccccssss"
   display="none"
   fill="#FC7F7F"
   d="M8.064,1.4  C7.156,1.38,6.351,1.753,5.732,2.275C5.124,2.788,4.711,3.42,4.398,4.035C3.774,5.26,3.475,6.414,2.908,7.173  c-0.483,0.65-1.224,1.135-2.013,1.315L0,8.646V10.8c1.843,0.457,5.033-1.792,5.506-4.325C6.03,5.322,6.454,3.693,7.883,3.408h0.049  l0.1-0.006c1.329,0.167,1.81,1.646,2.282,2.701c0.816,3.09,3.985,4.793,5.687,4.59V8.568l-0.797-0.166  c-0.888-0.183-1.726-0.729-2.248-1.467c-0.524-0.739-0.819-1.83-1.424-2.988c-0.304-0.581-0.698-1.178-1.271-1.668  C9.678,1.784,8.924,1.418,8.064,1.4z" />
<path
   id="path16308_2_"
   sodipodi:nodetypes="sssscccccccccccssss"
   display="none"
   fill="#FC7F7F"
   d="M8.064,2.835  C7.156,2.815,6.351,3.188,5.732,3.71c-0.608,0.513-1.021,1.145-1.334,1.76C3.774,6.695,3.475,7.85,2.908,8.608  c-0.483,0.65-1.224,1.136-2.013,1.315L0,10.082v2.153c1.843,0.457,5.033-1.792,5.506-4.325C6.03,6.758,6.454,5.128,7.883,4.844  h0.049l0.1-0.006c1.329,0.167,1.81,1.646,2.282,2.701c0.816,3.09,3.985,4.793,5.687,4.59v-2.125l-0.797-0.166  c-0.888-0.183-1.726-0.729-2.248-1.466c-0.524-0.739-0.819-1.83-1.424-2.988c-0.304-0.581-0.698-1.178-1.271-1.668  C9.678,3.22,8.924,2.854,8.064,2.835z" />
<path
   id="path16308_1_"
   sodipodi:nodetypes="sssscccccccccccssss"
   display="none"
   fill="#FC7F7F"
   d="M0,6.91v2.139  c1.578,0,16.001,0,16.001,0V6.91H0z" />
<path
   display="none"
   fill="#FC7F7F"
   d="M10.064,9.872C9.579,8.813,9.3,6.726,7.882,6.742C6.454,7.026,6.5,8.686,5.976,9.842  C5.39,11.51,1.708,12.982,0,13.574V16c4,0,12,0,16,0v-2.537C14.176,12.84,10.674,11.646,10.064,9.872z"
   id="path2040" />
<path
   display="none"
   fill="#FC7F7F"
   d="M0,8c0,0,0.917,2.709,2.104,2.479S3,5.375,4.063,5.167s0.521,6.083,2.188,5.958  S6.104,4.313,8.458,3.438s-1.583,7.979,0.563,8.688s2.208-8.479,4.521-9.729s-1.292,10.271,1.375,10.75"
   id="path2042" />


<path
   d="M 0,0 14.842,0.004 16,0 Z"
   id="rect12437" /></svg>)T3DSVG";
		}
		if (p_name == "height_flat") {
			return R"T3DSVG(<?xml version="1.0" encoding="utf-8"?>
<!-- Generator: Adobe Illustrator 16.0.3, SVG Export Plug-In . SVG Version: 6.00 Build 0)  -->
<!DOCTYPE svg PUBLIC "-//W3C//DTD SVG 1.1//EN" "http://www.w3.org/Graphics/SVG/1.1/DTD/svg11.dtd">
<svg version="1.1"
	 id="svg2" xmlns:dc="http://purl.org/dc/elements/1.1/" xmlns:cc="http://creativecommons.org/ns#" xmlns:rdf="http://www.w3.org/1999/02/22-rdf-syntax-ns#" xmlns:svg="http://www.w3.org/2000/svg" xmlns:sodipodi="http://sodipodi.sourceforge.net/DTD/sodipodi-0.dtd" xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape" sodipodi:docname="icon_height_flat.svg" inkscape:version="1.2.2 (732a01da63, 2022-12-09)"
	 xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink" x="0px" y="0px" width="16px" height="16px"
	 viewBox="0 0 16 16" enable-background="new 0 0 16 16" xml:space="preserve">
<defs>
	
	<inkscape:path-effect  lpeversion="1" effect="spiro" is_visible="true" id="path-effect4977"></inkscape:path-effect>
	<inkscape:path-effect  lpeversion="1" effect="spiro" is_visible="true" id="path-effect4245"></inkscape:path-effect>
	<inkscape:path-effect  lpeversion="1" effect="spiro" is_visible="true" id="path-effect3156"></inkscape:path-effect>
	<inkscape:path-effect  lpeversion="1" effect="spiro" is_visible="true" id="path-effect2324"></inkscape:path-effect>
	
		<inkscape:path-effect  lpeversion="1" effect="powerstroke" is_visible="true" scale_width="1" miter_limit="4" linejoin_type="spiro" sort_points="true" not_jump="true" offset_points="0.76255776,0.35156248" id="path-effect2285" start_linecap_type="round" end_linecap_type="round" interpolator_type="CentripetalCatmullRom" interpolator_beta="0.75">
		</inkscape:path-effect>
	
		<inkscape:path-effect  lpeversion="1" effect="simplify" is_visible="true" step="1" helper_size="0" smooth_angles="0" threshold="0.0028332064" steps="1" id="path-effect2283" simplify_individual_paths="false" simplify_just_coalesce="false">
		</inkscape:path-effect>
</defs>
<sodipodi:namedview  inkscape:cy="6.8059028" inkscape:cx="11.866136" inkscape:zoom="22.627417" showgrid="false" guidetolerance="10" gridtolerance="10" objecttolerance="10" borderopacity="1" pagecolor="#ffffff" bordercolor="#666666" id="namedview8" inkscape:current-layer="svg2" inkscape:window-maximized="1" inkscape:window-y="-8" inkscape:window-x="-8" inkscape:object-nodes="true" inkscape:snap-grids="false" inkscape:window-height="1009" inkscape:window-width="1920" inkscape:pageshadow="2" inkscape:pageopacity="0" inkscape:object-paths="false" inkscape:snap-smooth-nodes="false" inkscape:snap-to-guides="true" inkscape:pagecheckerboard="0" inkscape:showpageshadow="0" inkscape:deskcolor="#d1d1d1" showguides="false">
	<inkscape:grid  type="xygrid" id="grid4140"></inkscape:grid>
</sodipodi:namedview>
<path id="path3133" sodipodi:nodetypes="cscccccccscc" fill="#FC7F7F" d="M4.398,8.417c-0.624,1.225-0.924,2.378-1.49,3.138
	c-0.483,0.649-1.225,1.135-2.014,1.314L0,13.027V16l1.158-0.004L16,16v-3.051l-0.797-0.164c-0.887-0.183-1.725-0.729-2.248-1.467
	c-0.525-0.738-0.82-1.83-1.424-2.988L4.398,8.417z"/>
<polygon fill="#FC7F7F" points="3.375,5.331 7.375,5.331 7.375,8.331 12.625,4.331 7.375,0.331 7.375,3.331 3.375,3.331 "/>
</svg>)T3DSVG";
		}
		if (p_name == "height_mul") {
			return R"T3DSVG(<?xml version="1.0" encoding="UTF-8" standalone="no"?>
<!-- Generator: Adobe Illustrator 16.0.3, SVG Export Plug-In . SVG Version: 6.00 Build 0)  -->

<svg
   version="1.1"
   id="svg2"
   inkscape:version="1.2.2 (732a01da63, 2022-12-09)"
   sodipodi:docname="icon_height_mul.svg"
   x="0px"
   y="0px"
   width="16px"
   height="16px"
   viewBox="0 0 16 16"
   enable-background="new 0 0 16 16"
   xml:space="preserve"
   xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape"
   xmlns:sodipodi="http://sodipodi.sourceforge.net/DTD/sodipodi-0.dtd"
   xmlns="http://www.w3.org/2000/svg"
   xmlns:svg="http://www.w3.org/2000/svg">
<defs
   id="defs2033">
	
	<inkscape:path-effect
   id="path-effect6469"
   is_visible="true"
   effect="spiro"
   lpeversion="1" />
	<inkscape:path-effect
   id="path-effect6463"
   is_visible="true"
   effect="spiro"
   lpeversion="1" />
	<inkscape:path-effect
   id="path-effect4977"
   is_visible="true"
   effect="spiro"
   lpeversion="1" />
	<inkscape:path-effect
   id="path-effect4245"
   is_visible="true"
   effect="spiro"
   lpeversion="1" />
	<inkscape:path-effect
   id="path-effect3156"
   is_visible="true"
   effect="spiro"
   lpeversion="1" />
	<inkscape:path-effect
   id="path-effect2324"
   is_visible="true"
   effect="spiro"
   lpeversion="1" />
	
		<inkscape:path-effect
   offset_points="0.76255776,0.35156248"
   not_jump="true"
   sort_points="true"
   linejoin_type="spiro"
   miter_limit="4"
   scale_width="1"
   id="path-effect2285"
   is_visible="true"
   effect="powerstroke"
   lpeversion="1"
   interpolator_beta="0.75"
   interpolator_type="CentripetalCatmullRom"
   end_linecap_type="round"
   start_linecap_type="round">
		</inkscape:path-effect>
	
		<inkscape:path-effect
   steps="1"
   threshold="0.0028332064"
   smooth_angles="0"
   helper_size="0"
   step="1"
   id="path-effect2283"
   is_visible="true"
   effect="simplify"
   lpeversion="1"
   simplify_just_coalesce="false"
   simplify_individual_paths="false">
		</inkscape:path-effect>
<inkscape:path-effect
   lpeversion="1"
   effect="spiro"
   is_visible="true"
   id="path-effect4977-4" /><inkscape:path-effect
   lpeversion="1"
   effect="spiro"
   is_visible="true"
   id="path-effect4245-1" /><inkscape:path-effect
   lpeversion="1"
   effect="spiro"
   is_visible="true"
   id="path-effect3156-8" /><inkscape:path-effect
   lpeversion="1"
   effect="spiro"
   is_visible="true"
   id="path-effect2324-5" /><inkscape:path-effect
   lpeversion="1"
   effect="powerstroke"
   is_visible="true"
   scale_width="1"
   miter_limit="4"
   linejoin_type="spiro"
   sort_points="true"
   not_jump="true"
   offset_points="0.76255776,0.35156248"
   id="path-effect2285-9"
   start_linecap_type="round"
   end_linecap_type="round"
   interpolator_type="CentripetalCatmullRom"
   interpolator_beta="0.75">
		</inkscape:path-effect><inkscape:path-effect
   lpeversion="1"
   effect="simplify"
   is_visible="true"
   step="1"
   helper_size="0"
   smooth_angles="0"
   threshold="0.0028332064"
   steps="1"
   id="path-effect2283-2"
   simplify_individual_paths="false"
   simplify_just_coalesce="false">
		</inkscape:path-effect></defs>
<sodipodi:namedview
   showguides="false"
   bordercolor="#666666"
   pagecolor="#ffffff"
   borderopacity="1"
   objecttolerance="10"
   gridtolerance="10"
   guidetolerance="10"
   showgrid="false"
   inkscape:zoom="11.313709"
   inkscape:cx="13.832776"
   inkscape:cy="18.031222"
   id="namedview8"
   inkscape:deskcolor="#d1d1d1"
   inkscape:showpageshadow="0"
   inkscape:pagecheckerboard="0"
   inkscape:snap-to-guides="true"
   inkscape:snap-smooth-nodes="false"
   inkscape:object-paths="false"
   inkscape:pageopacity="0"
   inkscape:pageshadow="2"
   inkscape:window-width="1920"
   inkscape:window-height="1009"
   inkscape:snap-grids="false"
   inkscape:object-nodes="true"
   inkscape:window-x="-8"
   inkscape:window-y="-8"
   inkscape:window-maximized="1"
   inkscape:current-layer="svg2">
	<inkscape:grid
   type="xygrid"
   id="grid4140" />
</sodipodi:namedview>
<path
   style="fill:#fc7f7f;fill-opacity:1;stroke-width:0.764771"
   d="M 1.5898438,5.5417983 C 1.0957744,5.5354539 0.56716339,5.5780631 0,5.6788781 V 15.955806 H 16 V 10.513229 C 8.6990968,16.833739 9.0008839,5.6369638 1.5898438,5.5417983 Z"
   id="path4012"
   sodipodi:nodetypes="sccccs" /><path
   id="path16308"
   sodipodi:nodetypes="sssscccccccccccssss"
   display="none"
   fill="#FC7F7F"
   d="M8.064,1.4  C7.156,1.38,6.351,1.753,5.732,2.275C5.124,2.788,4.711,3.42,4.398,4.035C3.774,5.26,3.475,6.414,2.908,7.173  c-0.483,0.65-1.224,1.135-2.013,1.315L0,8.646V10.8c1.843,0.457,5.033-1.792,5.506-4.325C6.03,5.322,6.454,3.693,7.883,3.408h0.049  l0.1-0.006c1.329,0.167,1.81,1.646,2.282,2.701c0.816,3.09,3.985,4.793,5.687,4.59V8.568l-0.797-0.166  c-0.888-0.183-1.726-0.729-2.248-1.467c-0.524-0.739-0.819-1.83-1.424-2.988c-0.304-0.581-0.698-1.178-1.271-1.668  C9.678,1.784,8.924,1.418,8.064,1.4z" />
<path
   id="path16308_2_"
   sodipodi:nodetypes="sssscccccccccccssss"
   display="none"
   fill="#FC7F7F"
   d="M8.064,2.835  C7.156,2.815,6.351,3.188,5.732,3.71c-0.608,0.513-1.021,1.145-1.334,1.76C3.774,6.695,3.475,7.85,2.908,8.608  c-0.483,0.65-1.224,1.136-2.013,1.315L0,10.082v2.153c1.843,0.457,5.033-1.792,5.506-4.325C6.03,6.758,6.454,5.128,7.883,4.844  h0.049l0.1-0.006c1.329,0.167,1.81,1.646,2.282,2.701c0.816,3.09,3.985,4.793,5.687,4.59v-2.125l-0.797-0.166  c-0.888-0.183-1.726-0.729-2.248-1.466c-0.524-0.739-0.819-1.83-1.424-2.988c-0.304-0.581-0.698-1.178-1.271-1.668  C9.678,3.22,8.924,2.854,8.064,2.835z" />
<path
   id="path16308_1_"
   sodipodi:nodetypes="sssscccccccccccssss"
   display="none"
   fill="#FC7F7F"
   d="M0,6.91v2.139  c1.578,0,16.001,0,16.001,0V6.91H0z" />
<path
   display="none"
   fill="#FC7F7F"
   d="M10.064,9.872C9.579,8.813,9.3,6.726,7.882,6.742C6.454,7.026,6.5,8.686,5.976,9.842  C5.39,11.51,1.708,12.982,0,13.574V16c4,0,12,0,16,0v-2.537C14.176,12.84,10.674,11.646,10.064,9.872z"
   id="path2040" />
<path
   display="none"
   fill="#FC7F7F"
   d="M0,8c0,0,0.917,2.709,2.104,2.479S3,5.375,4.063,5.167s0.521,6.083,2.188,5.958  S6.104,4.313,8.458,3.438s-1.583,7.979,0.563,8.688s2.208-8.479,4.521-9.729s-1.292,10.271,1.375,10.75"
   id="path2042" />


<path
   d="M 0,0 14.842,0.004 16,0 Z"
   id="rect12437" /><path
   id="path7096"
   style="fill:#fc7f7f;fill-opacity:1;stroke-width:0.764771"
   d="M 0,2.0234375 V 3.8085938 C 2.8512164,3.4688215 4.2747356,4.3685854 5.2041205,5.9137947 6.7118368,6.8603322 6.6718914,7.2163955 8.3808594,8.5644531 6.2801351,4.1747406 5.2031416,1.5917313 0,2.0234375 Z"
   sodipodi:nodetypes="ccccc" /></svg>)T3DSVG";
		}
		if (p_name == "height_slope") {
			return R"T3DSVG(<?xml version="1.0" encoding="UTF-8" standalone="no"?>
<!-- Generator: Adobe Illustrator 16.0.3, SVG Export Plug-In . SVG Version: 6.00 Build 0)  -->

<svg
   version="1.1"
   id="svg2"
   sodipodi:docname="icon_height_slope.svg"
   inkscape:version="1.3 (0e150ed6c4, 2023-07-21)"
   x="0px"
   y="0px"
   width="16px"
   height="16px"
   viewBox="0 0 16 16"
   enable-background="new 0 0 16 16"
   xml:space="preserve"
   xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape"
   xmlns:sodipodi="http://sodipodi.sourceforge.net/DTD/sodipodi-0.dtd"
   xmlns="http://www.w3.org/2000/svg"
   xmlns:svg="http://www.w3.org/2000/svg">&#10;<defs
   id="defs1">&#10;	&#10;	<inkscape:path-effect
   lpeversion="1"
   effect="spiro"
   is_visible="true"
   id="path-effect4977" />&#10;	<inkscape:path-effect
   lpeversion="1"
   effect="spiro"
   is_visible="true"
   id="path-effect4245" />&#10;	<inkscape:path-effect
   lpeversion="1"
   effect="spiro"
   is_visible="true"
   id="path-effect3156" />&#10;	<inkscape:path-effect
   lpeversion="1"
   effect="spiro"
   is_visible="true"
   id="path-effect2324" />&#10;	&#10;		<inkscape:path-effect
   lpeversion="1"
   effect="powerstroke"
   is_visible="true"
   scale_width="1"
   miter_limit="4"
   linejoin_type="spiro"
   sort_points="true"
   not_jump="true"
   offset_points="0.76255776,0.35156248"
   id="path-effect2285"
   start_linecap_type="round"
   end_linecap_type="round"
   interpolator_type="CentripetalCatmullRom"
   interpolator_beta="0.75">&#10;		</inkscape:path-effect>&#10;	&#10;		<inkscape:path-effect
   lpeversion="1"
   effect="simplify"
   is_visible="true"
   step="1"
   helper_size="0"
   smooth_angles="0"
   threshold="0.0028332064"
   steps="1"
   id="path-effect2283"
   simplify_individual_paths="false"
   simplify_just_coalesce="false">&#10;		</inkscape:path-effect>&#10;</defs>&#10;<sodipodi:namedview
   inkscape:cy="27.665553"
   inkscape:cx="-14.760854"
   inkscape:zoom="5.6568543"
   showgrid="false"
   guidetolerance="10"
   gridtolerance="10"
   objecttolerance="10"
   borderopacity="1"
   pagecolor="#ffffff"
   bordercolor="#666666"
   id="namedview8"
   inkscape:current-layer="svg2"
   inkscape:window-maximized="1"
   inkscape:window-y="32"
   inkscape:window-x="0"
   inkscape:object-nodes="true"
   inkscape:snap-grids="false"
   inkscape:window-height="1011"
   inkscape:window-width="1920"
   inkscape:pageshadow="2"
   inkscape:pageopacity="0"
   inkscape:object-paths="false"
   inkscape:snap-smooth-nodes="false"
   inkscape:snap-to-guides="true"
   inkscape:pagecheckerboard="0"
   inkscape:showpageshadow="0"
   inkscape:deskcolor="#d1d1d1"
   showguides="false">&#10;	<inkscape:grid
   type="xygrid"
   id="grid4140"
   originx="0"
   originy="0"
   spacingy="1"
   spacingx="1"
   units="px"
   visible="false" />&#10;</sodipodi:namedview>&#10;&#10;<polygon
   fill="#fc7f7f"
   points="3.375,5.331 7.375,5.331 7.375,8.331 12.625,4.331 7.375,0.331 7.375,3.331 3.375,3.331 "
   id="polygon1"
   transform="rotate(45,9.0843727,9.1561132)" />&#10;<path
   style="fill:#fc7f7f;fill-opacity:1;stroke:none;stroke-width:2"
   d="M 0,0 16,16 H 0 Z"
   id="path1"
   sodipodi:nodetypes="cccc" /></svg>)T3DSVG";
		}
		if (p_name == "height_smooth") {
			return R"T3DSVG(<?xml version="1.0" encoding="utf-8"?>
<!-- Generator: Adobe Illustrator 16.0.3, SVG Export Plug-In . SVG Version: 6.00 Build 0)  -->
<!DOCTYPE svg PUBLIC "-//W3C//DTD SVG 1.1//EN" "http://www.w3.org/Graphics/SVG/1.1/DTD/svg11.dtd">
<svg version="1.1"
	 id="svg2" xmlns:dc="http://purl.org/dc/elements/1.1/" xmlns:cc="http://creativecommons.org/ns#" xmlns:rdf="http://www.w3.org/1999/02/22-rdf-syntax-ns#" xmlns:svg="http://www.w3.org/2000/svg" xmlns:sodipodi="http://sodipodi.sourceforge.net/DTD/sodipodi-0.dtd" xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape" sodipodi:docname="icon_heightmap_smooth.svg" inkscape:version="0.91 r13725"
	 xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink" x="0px" y="0px" width="16px" height="16px"
	 viewBox="0 0 16 16" enable-background="new 0 0 16 16" xml:space="preserve">
<sodipodi:namedview  inkscape:cy="6.6592524" inkscape:cx="-4.9969866" inkscape:zoom="16" showgrid="true" guidetolerance="10" gridtolerance="10" objecttolerance="10" borderopacity="1" pagecolor="#ffffff" bordercolor="#666666" id="namedview8" inkscape:current-layer="svg2" inkscape:window-maximized="0" inkscape:window-y="160" inkscape:window-x="365" inkscape:object-nodes="true" inkscape:snap-page="true" inkscape:snap-bbox="false" inkscape:snap-global="true" inkscape:snap-grids="true" inkscape:window-height="826" inkscape:window-width="1461" inkscape:pageshadow="2" inkscape:pageopacity="0">
	<inkscape:grid  type="xygrid" id="grid4142"></inkscape:grid>
</sodipodi:namedview>
<path id="path5360" sodipodi:nodetypes="ccccc" inkscape:connector-curvature="0" fill="#F37D7F" fill-opacity="0.9961" d="M0,16
	V8.969C6.406,4.281,9.938,4.25,16,9c0,5,0,7,0,7H0z"/>
</svg>)T3DSVG";
		}
		if (p_name == "height_sub") {
			return R"T3DSVG(<?xml version="1.0" encoding="utf-8"?>
<!-- Generator: Adobe Illustrator 16.0.3, SVG Export Plug-In . SVG Version: 6.00 Build 0)  -->
<!DOCTYPE svg PUBLIC "-//W3C//DTD SVG 1.1//EN" "http://www.w3.org/Graphics/SVG/1.1/DTD/svg11.dtd">
<svg version="1.1"
	 id="svg2" xmlns:dc="http://purl.org/dc/elements/1.1/" xmlns:cc="http://creativecommons.org/ns#" xmlns:rdf="http://www.w3.org/1999/02/22-rdf-syntax-ns#" xmlns:svg="http://www.w3.org/2000/svg" xmlns:sodipodi="http://sodipodi.sourceforge.net/DTD/sodipodi-0.dtd" xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape" sodipodi:docname="icon_height_sub.svg" inkscape:version="1.2.2 (732a01da63, 2022-12-09)"
	 xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink" x="0px" y="0px" width="16px" height="16px"
	 viewBox="0 0 16 16" enable-background="new 0 0 16 16" xml:space="preserve">
<defs>
	
	<inkscape:path-effect  lpeversion="1" effect="spiro" is_visible="true" id="path-effect4977"></inkscape:path-effect>
	<inkscape:path-effect  lpeversion="1" effect="spiro" is_visible="true" id="path-effect4245"></inkscape:path-effect>
	<inkscape:path-effect  lpeversion="1" effect="spiro" is_visible="true" id="path-effect3156"></inkscape:path-effect>
	<inkscape:path-effect  lpeversion="1" effect="spiro" is_visible="true" id="path-effect2324"></inkscape:path-effect>
	
		<inkscape:path-effect  lpeversion="1" effect="powerstroke" is_visible="true" scale_width="1" miter_limit="4" linejoin_type="spiro" sort_points="true" not_jump="true" offset_points="0.76255776,0.35156248" id="path-effect2285" start_linecap_type="round" end_linecap_type="round" interpolator_type="CentripetalCatmullRom" interpolator_beta="0.75">
		</inkscape:path-effect>
	
		<inkscape:path-effect  lpeversion="1" effect="simplify" is_visible="true" step="1" helper_size="0" smooth_angles="0" threshold="0.0028332064" steps="1" id="path-effect2283" simplify_individual_paths="false" simplify_just_coalesce="false">
		</inkscape:path-effect>
</defs>
<sodipodi:namedview  inkscape:cy="10.871767" inkscape:cx="2.7179417" inkscape:zoom="22.627417" showgrid="false" guidetolerance="10" gridtolerance="10" objecttolerance="10" borderopacity="1" pagecolor="#ffffff" bordercolor="#666666" id="namedview8" inkscape:current-layer="svg2" inkscape:window-maximized="1" inkscape:window-y="-8" inkscape:window-x="-8" inkscape:object-nodes="true" inkscape:snap-grids="false" inkscape:window-height="1009" inkscape:window-width="1920" inkscape:pageshadow="2" inkscape:pageopacity="0" inkscape:object-paths="false" inkscape:snap-smooth-nodes="false" inkscape:snap-to-guides="true" inkscape:pagecheckerboard="0" inkscape:showpageshadow="0" inkscape:deskcolor="#d1d1d1" showguides="false">
	<inkscape:grid  type="xygrid" id="grid4140"></inkscape:grid>
</sodipodi:namedview>
<path id="rect12437" fill="#FC7F7F" d="M0,0l14.842,0.004L16,0H0z M7,1.25v4H4l4,5.25l4-5.25H9v-4H7z M16,6.021L15.105,6.18
	c-0.789,0.18-1.53,0.666-2.014,1.314c-0.566,0.76-0.866,1.914-1.49,3.139c-0.313,0.615-0.726,1.247-1.334,1.76
	c-0.619,0.521-1.424,0.895-2.332,0.875c-0.859-0.019-1.613-0.384-2.195-0.881c-0.573-0.489-0.968-1.086-1.271-1.668
	C3.865,9.561,3.57,8.469,3.045,7.73C2.521,6.993,1.683,6.447,0.797,6.264L0,6.1V16h16V6.021z"/>
</svg>)T3DSVG";
		}
		if (p_name == "holes") {
			return R"T3DSVG(<?xml version="1.0" encoding="utf-8"?>
<!-- Generator: Adobe Illustrator 16.0.3, SVG Export Plug-In . SVG Version: 6.00 Build 0)  -->
<!DOCTYPE svg PUBLIC "-//W3C//DTD SVG 1.1 Tiny//EN" "http://www.w3.org/Graphics/SVG/1.1/DTD/svg11-tiny.dtd">
<svg version="1.1" baseProfile="tiny"
	 id="svg2" xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape" xmlns:sodipodi="http://sodipodi.sourceforge.net/DTD/sodipodi-0.dtd" xmlns:svg="http://www.w3.org/2000/svg" xmlns:rdf="http://www.w3.org/1999/02/22-rdf-syntax-ns#" xmlns:cc="http://creativecommons.org/ns#" xmlns:dc="http://purl.org/dc/elements/1.1/" sodipodi:docname="icon_map_add.svg" inkscape:version="1.2.2 (732a01da63, 2022-12-09)"
	 xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink" x="0px" y="0px" width="16px" height="16px"
	 viewBox="0 0 16 16" xml:space="preserve">
<path id="rect3461" fill="#FC7F7F" d="M0-0.045V16h16V-0.045H0z M8.542,2.167l0.833,3.125l2.906-1.729l-1.073,3.479l1.886,3.052
	L9.875,9.833l0.75,3.979L8,11.188L4.406,13.25l1.635-3.583L2.063,9.469l2.646-1.76l-1.167-4.25l3,1.958L8.542,2.167z"/>
</svg>)T3DSVG";
		}
		if (p_name == "layers") {
			return R"T3DSVG(<?xml version="1.0" encoding="UTF-8" standalone="no"?>
<svg
   height="16"
   viewBox="0 0 16 16"
   width="16"
   version="1.1"
   id="svg37"
   sodipodi:docname="icon_terrain_layer_material.svg"
   inkscape:version="1.2.2 (732a01da63, 2022-12-09)"
   xml:space="preserve"
   xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape"
   xmlns:sodipodi="http://sodipodi.sourceforge.net/DTD/sodipodi-0.dtd"
   xmlns="http://www.w3.org/2000/svg"
   xmlns:svg="http://www.w3.org/2000/svg"><defs
     id="defs41"><linearGradient
       id="linearGradient5133"
       gradientUnits="userSpaceOnUse"
       x1="8.3533525"
       x2="8.3533525"
       y1="8.3028736"
       y2="12.261972"><stop
         offset="0.22192921"
         stop-color="#5fb2ff"
         id="stop5129"
         style="stop-color:#774343;stop-opacity:1;" /><stop
         offset="1"
         stop-color="#a2d2ff"
         id="stop5131"
         style="stop-color:#874949;stop-opacity:0;" /></linearGradient><linearGradient
       id="linearGradient5117"
       gradientUnits="userSpaceOnUse"
       x1="8.3533525"
       x2="8.3533525"
       y1="8.3028736"
       y2="12.261972"><stop
         offset="0.33542365"
         stop-color="#5fb2ff"
         id="stop5113"
         style="stop-color:#654444;stop-opacity:1;" /><stop
         offset="1"
         stop-color="#a2d2ff"
         id="stop5115"
         style="stop-color:#472323;stop-opacity:0;" /></linearGradient><linearGradient
       id="linearGradient986"
       gradientUnits="userSpaceOnUse"
       x1="8.3533525"
       x2="8.3533525"
       y1="8.3028736"
       y2="12.261972"><stop
         offset="0.33542365"
         stop-color="#5fb2ff"
         id="stop982"
         style="stop-color:#ffa7a7;stop-opacity:1;" /><stop
         offset="1"
         stop-color="#a2d2ff"
         id="stop984"
         style="stop-color:#fc7f7f;stop-opacity:1;" /></linearGradient></defs><sodipodi:namedview
     id="namedview39"
     pagecolor="#505050"
     bordercolor="#eeeeee"
     borderopacity="1"
     inkscape:showpageshadow="0"
     inkscape:pageopacity="0"
     inkscape:pagecheckerboard="0"
     inkscape:deskcolor="#505050"
     showgrid="false"
     inkscape:zoom="25.1875"
     inkscape:cx="4.4665012"
     inkscape:cy="9.9652606"
     inkscape:window-width="1920"
     inkscape:window-height="1009"
     inkscape:window-x="-8"
     inkscape:window-y="-8"
     inkscape:window-maximized="1"
     inkscape:current-layer="g35" /><linearGradient
     id="a"
     gradientUnits="userSpaceOnUse"
     x1="8.3533525"
     x2="8.3533525"
     y1="8.3028736"
     y2="12.261972"><stop
       offset="0.22192921"
       stop-color="#5fb2ff"
       id="stop974"
       style="stop-color:#fcaaaa;stop-opacity:1;" /><stop
       offset="1"
       stop-color="#a2d2ff"
       id="stop28"
       style="stop-color:#fc7f7f;stop-opacity:1;" /></linearGradient><g
     transform="matrix(1.1122949,0,0,1.1122949,-0.89835899,-2.0106539)"
     id="g35"><path
       id="path31"
       style="fill:#80ff45;fill-opacity:1"
       d="M 2.99381 10.750674 L 1.0008162 11.605817 L 7.9999998 14.604966 L 14.999183 11.605817 L 13.00619 10.750674 L 7.9999998 12.896434 L 2.99381 10.750674 z " /><path
       id="path1728"
       style="fill:#ff4545;fill-opacity:1"
       d="M 3.3713375 8.1114933 L 1.0008162 9.1264276 L 7.9999998 12.127332 L 14.999183 9.1264276 L 12.628662 8.1114933 L 7.9999998 10.095707 L 3.3713375 8.1114933 z " /><path
       d="M 1,6.3889173 8,9.3889174 15,6.3889173 8,3.388917 Z"
       fill="#a2d2ff"
       fill-rule="evenodd"
       id="path1730"
       style="fill:#45d7ff;fill-opacity:1" /></g></svg>)T3DSVG";
		}
		if (p_name == "multimesh") {
			return R"T3DSVG(<?xml version="1.0" encoding="UTF-8" standalone="no"?>
<svg
   height="16"
   viewBox="0 0 16 16"
   width="16"
   version="1.1"
   id="svg347"
   sodipodi:docname="icon_multimesh.svg"
   inkscape:version="1.2.2 (732a01da63, 2022-12-09)"
   xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape"
   xmlns:sodipodi="http://sodipodi.sourceforge.net/DTD/sodipodi-0.dtd"
   xmlns="http://www.w3.org/2000/svg"
   xmlns:svg="http://www.w3.org/2000/svg">
  <defs
     id="defs351" />
  <sodipodi:namedview
     id="namedview349"
     pagecolor="#505050"
     bordercolor="#eeeeee"
     borderopacity="1"
     inkscape:showpageshadow="0"
     inkscape:pageopacity="0"
     inkscape:pagecheckerboard="0"
     inkscape:deskcolor="#505050"
     showgrid="false"
     inkscape:zoom="9.1592425"
     inkscape:cx="34.282311"
     inkscape:cy="22.709301"
     inkscape:window-width="1920"
     inkscape:window-height="1009"
     inkscape:window-x="-8"
     inkscape:window-y="-8"
     inkscape:window-maximized="1"
     inkscape:current-layer="svg347" />
  <path
     id="rect407"
     style="fill:#fc7f7f;stroke-width:2;stroke-linecap:round;paint-order:stroke fill markers"
     d="M 6.0979438,0.77152202 C 6.8581408,4.4407702 5.7042356,7.7264626 5.1336984,11.190982 4.5757087,8.429094 3.2699283,6.7549012 1.5824318,5.6359318 c 1.3386435,2.9076959 1.5327268,5.8153912 1.6595367,8.7230872 0.077524,1.556539 3.6893493,0.794317 8.7241545,-0.0772 -0.03898,-3.016292 1.350549,-4.3130746 2.624849,-7.6815876 C 13.134598,7.4583791 11.199788,9.072073 10.151276,11.663638 10.854206,8.7574539 11.968962,6.3154278 11.232097,2.8950308 10.675451,6.4379169 8.5380144,8.4925307 7.6805734,11.33356 7.3816525,7.5053532 8.4544829,3.7178929 6.0979438,0.77152202 Z"
     sodipodi:nodetypes="cccccccccc" />
</svg>)T3DSVG";
		}
		if (p_name == "navigation") {
			return R"T3DSVG(<?xml version="1.0" encoding="utf-8"?>
<!-- Generator: Adobe Illustrator 16.0.3, SVG Export Plug-In . SVG Version: 6.00 Build 0)  -->
<!DOCTYPE svg PUBLIC "-//W3C//DTD SVG 1.1//EN" "http://www.w3.org/Graphics/SVG/1.1/DTD/svg11.dtd">
<svg version="1.1"
	 id="svg2" xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape" xmlns:sodipodi="http://sodipodi.sourceforge.net/DTD/sodipodi-0.dtd" xmlns:svg="http://www.w3.org/2000/svg" xmlns:rdf="http://www.w3.org/1999/02/22-rdf-syntax-ns#" xmlns:cc="http://creativecommons.org/ns#" xmlns:dc="http://purl.org/dc/elements/1.1/" sodipodi:docname="icon_height_add.svg" inkscape:version="1.2.2 (732a01da63, 2022-12-09)"
	 xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink" x="0px" y="0px" width="16px" height="16px"
	 viewBox="0 0 16 16" enable-background="new 0 0 16 16" xml:space="preserve">
<g id="Compass_Rose">
	<g>
		<g>
			<path fill="none" stroke="#FC7F7F" stroke-width="0.2239" d="M6.345,5.199c0.211-0.125,0.434-0.226,0.671-0.301
				C7.326,4.8,7.658,4.747,8,4.747c0.604,0,1.171,0.164,1.655,0.452L7.966,0.34L6.345,5.199z"/>
			<path fill="#FC7F7F" stroke="#FC7F7F" stroke-width="0.2239" d="M8,4.747c0.604,0,1.171,0.164,1.655,0.452L7.966,0.34v4.408
				L8,4.747z"/>
		</g>
		<g>
			<path fill="none" stroke="#FC7F7F" stroke-width="0.2239" d="M5.199,9.655C5.075,9.447,4.975,9.221,4.898,8.984
				C4.801,8.674,4.748,8.342,4.748,8c0-0.605,0.164-1.171,0.452-1.656L0.34,8.034L5.199,9.655z"/>
			<path fill="#FC7F7F" stroke="#FC7F7F" stroke-width="0.2239" d="M4.748,8c0-0.605,0.164-1.171,0.452-1.656L0.34,8.034h4.408
				L4.748,8z"/>
		</g>
		<g>
			<path fill="none" stroke="#FC7F7F" stroke-width="0.2239" d="M9.655,10.801c-0.208,0.125-0.435,0.226-0.671,0.3
				c-0.311,0.099-0.642,0.15-0.984,0.15c-0.605,0-1.17-0.163-1.655-0.45l1.689,4.859L9.655,10.801z"/>
			<path fill="#FC7F7F" stroke="#FC7F7F" stroke-width="0.2239" d="M8,11.251c-0.605,0-1.17-0.163-1.655-0.45l1.689,4.859v-4.409H8z
				"/>
		</g>
		<g>
			<path fill="none" stroke="#FC7F7F" stroke-width="0.2239" d="M10.801,6.345c0.125,0.21,0.226,0.435,0.3,0.67
				C11.2,7.326,11.255,7.657,11.255,8c0,0.603-0.167,1.17-0.454,1.655l4.859-1.689L10.801,6.345z"/>
			<path fill="#FC7F7F" stroke="#FC7F7F" stroke-width="0.2239" d="M11.255,8c0,0.603-0.167,1.17-0.454,1.655l4.859-1.689h-4.409
				L11.255,8z"/>
		</g>
	</g>
	<path fill="none" stroke="#FC7F7F" stroke-width="0.2239" d="M9.655,5.199c0.957,0.566,1.598,1.61,1.598,2.801
		c0,1.795-1.457,3.25-3.253,3.25c-1.796,0-3.252-1.455-3.252-3.25c0-1.193,0.641-2.236,1.597-2.801
		c0.211-0.125,0.434-0.226,0.671-0.301C7.326,4.8,7.658,4.747,8,4.747C8.604,4.747,9.171,4.911,9.655,5.199z"/>
	<path display="none" fill="#FC7F7F" stroke="#FC7F7F" stroke-width="0.2239" d="M8.373,7.369C8.588,7.497,8.732,7.731,8.732,8
		c0,0.405-0.328,0.732-0.732,0.732C7.596,8.731,7.268,8.404,7.268,8c0-0.268,0.144-0.503,0.36-0.63
		c0.047-0.028,0.098-0.051,0.15-0.067C7.849,7.279,7.923,7.268,8,7.268C8.136,7.268,8.264,7.304,8.373,7.369z"/>
</g>
</svg>)T3DSVG";
		}
		if (p_name == "picker_checked") {
			return R"T3DSVG(<?xml version="1.0" encoding="UTF-8" standalone="no"?>
<svg
   height="16"
   viewBox="0 0 16 16"
   width="16"
   version="1.1"
   id="svg1109"
   sodipodi:docname="icon_picker_checked.svg"
   inkscape:version="1.3 (0e150ed6c4, 2023-07-21)"
   xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape"
   xmlns:sodipodi="http://sodipodi.sourceforge.net/DTD/sodipodi-0.dtd"
   xmlns="http://www.w3.org/2000/svg"
   xmlns:svg="http://www.w3.org/2000/svg">
  <defs
     id="defs1113" />
  <sodipodi:namedview
     id="namedview1111"
     pagecolor="#505050"
     bordercolor="#eeeeee"
     borderopacity="1"
     inkscape:showpageshadow="0"
     inkscape:pageopacity="0"
     inkscape:pagecheckerboard="0"
     inkscape:deskcolor="#505050"
     showgrid="false"
     inkscape:zoom="50.375"
     inkscape:cx="7.9602978"
     inkscape:cy="7.9702233"
     inkscape:window-width="1920"
     inkscape:window-height="1011"
     inkscape:window-x="0"
     inkscape:window-y="32"
     inkscape:window-maximized="1"
     inkscape:current-layer="svg1109" />
  <path
     d="M 13.586344,7.223 15.000406,8.6370625 8.637125,15.000344 5.809,12.172219 7.2230625,10.758156 8.637125,12.172219 Z"
     style="display:inline;fill:#8eef97"
     id="path2" />
  <path
     id="path1107"
     style="fill:#ffffff;fill-opacity:1"
     d="M 7.7597656 1.0136719 A 2 2 0 0 0 6 3 L 6 5 L 5 5 L 5 7 L 6 7 L 6 10.566406 L 7 9.5664062 L 7 7 L 9 7 L 9 10.394531 L 10 9.3945312 L 10 7 L 11 7 L 11 5 L 10 5 L 10 3 A 2 2 0 0 0 7.7597656 1.0136719 z M 7 14.777344 L 7 15 L 7.2226562 15 L 7 14.777344 z " />
</svg>)T3DSVG";
		}
		if (p_name == "region_add") {
			return R"T3DSVG(<?xml version="1.0" encoding="UTF-8" standalone="no"?>
<svg
   width="16"
   height="16"
   version="1.1"
   viewBox="0 0 16 16"
   id="svg2"
   inkscape:version="1.2.2 (732a01da63, 2022-12-09)"
   sodipodi:docname="icon_map_add.svg"
   xml:space="preserve"
   xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape"
   xmlns:sodipodi="http://sodipodi.sourceforge.net/DTD/sodipodi-0.dtd"
   xmlns="http://www.w3.org/2000/svg"
   xmlns:svg="http://www.w3.org/2000/svg"
   xmlns:rdf="http://www.w3.org/1999/02/22-rdf-syntax-ns#"
   xmlns:cc="http://creativecommons.org/ns#"
   xmlns:dc="http://purl.org/dc/elements/1.1/"><metadata
     id="metadata12"><rdf:RDF><cc:Work
         rdf:about=""><dc:format>image/svg+xml</dc:format><dc:type
           rdf:resource="http://purl.org/dc/dcmitype/StillImage" /></cc:Work></rdf:RDF></metadata><defs
     id="defs10"><linearGradient
       id="linearGradient5133"
       gradientUnits="userSpaceOnUse"
       x1="8.3533525"
       x2="8.3533525"
       y1="8.3028736"
       y2="12.261972"><stop
         offset="0.22192921"
         stop-color="#5fb2ff"
         id="stop5129"
         style="stop-color:#774343;stop-opacity:1;" /><stop
         offset="1"
         stop-color="#a2d2ff"
         id="stop5131"
         style="stop-color:#874949;stop-opacity:0;" /></linearGradient><linearGradient
       id="linearGradient5117"
       gradientUnits="userSpaceOnUse"
       x1="8.3533525"
       x2="8.3533525"
       y1="8.3028736"
       y2="12.261972"><stop
         offset="0.33542365"
         stop-color="#5fb2ff"
         id="stop5113"
         style="stop-color:#654444;stop-opacity:1;" /><stop
         offset="1"
         stop-color="#a2d2ff"
         id="stop5115"
         style="stop-color:#472323;stop-opacity:0;" /></linearGradient><linearGradient
       id="linearGradient986"
       gradientUnits="userSpaceOnUse"
       x1="8.3533525"
       x2="8.3533525"
       y1="8.3028736"
       y2="12.261972"><stop
         offset="0.33542365"
         stop-color="#5fb2ff"
         id="stop982"
         style="stop-color:#ffa7a7;stop-opacity:1;" /><stop
         offset="1"
         stop-color="#a2d2ff"
         id="stop984"
         style="stop-color:#fc7f7f;stop-opacity:1;" /></linearGradient></defs><sodipodi:namedview
     pagecolor="#ffffff"
     bordercolor="#666666"
     borderopacity="1"
     objecttolerance="10"
     gridtolerance="10"
     guidetolerance="10"
     inkscape:pageopacity="0"
     inkscape:pageshadow="2"
     inkscape:window-width="1920"
     inkscape:window-height="1009"
     id="namedview8"
     showgrid="true"
     inkscape:zoom="32.000001"
     inkscape:cx="5.4218748"
     inkscape:cy="8.6249996"
     inkscape:window-x="-8"
     inkscape:window-y="-8"
     inkscape:window-maximized="1"
     inkscape:current-layer="svg2"
     inkscape:object-paths="false"
     inkscape:snap-smooth-nodes="false"
     inkscape:object-nodes="true"
     inkscape:snap-grids="false"
     inkscape:snap-to-guides="true"
     inkscape:pagecheckerboard="0"
     inkscape:showpageshadow="0"
     inkscape:deskcolor="#d1d1d1"><inkscape:grid
       type="xygrid"
       id="grid4140" /></sodipodi:namedview><path
     id="rect3461"
     style="fill:#fc7f7f;stroke-width:1.92851;stroke-linecap:round;paint-order:stroke fill markers"
     d="M 0 -0.044921875 L 0 16 L 16 16 L 16 -0.044921875 L 0 -0.044921875 z M 6.8925781 2.953125 L 9.203125 2.953125 L 9.203125 7 L 13.246094 7 L 13.246094 9.3105469 L 9.203125 9.3105469 L 9.203125 13.353516 L 6.8925781 13.353516 L 6.8925781 9.3105469 L 2.8496094 9.3105469 L 2.8496094 7 L 6.8925781 7 L 6.8925781 2.953125 z " /></svg>)T3DSVG";
		}
		if (p_name == "region_remove") {
			return R"T3DSVG(<?xml version="1.0" encoding="UTF-8" standalone="no"?>
<svg
   width="16"
   height="16"
   version="1.1"
   viewBox="0 0 16 16"
   id="svg2"
   inkscape:version="1.2.2 (732a01da63, 2022-12-09)"
   sodipodi:docname="icon_map_remove.svg"
   xml:space="preserve"
   xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape"
   xmlns:sodipodi="http://sodipodi.sourceforge.net/DTD/sodipodi-0.dtd"
   xmlns="http://www.w3.org/2000/svg"
   xmlns:svg="http://www.w3.org/2000/svg"
   xmlns:rdf="http://www.w3.org/1999/02/22-rdf-syntax-ns#"
   xmlns:cc="http://creativecommons.org/ns#"
   xmlns:dc="http://purl.org/dc/elements/1.1/"><metadata
     id="metadata12"><rdf:RDF><cc:Work
         rdf:about=""><dc:format>image/svg+xml</dc:format><dc:type
           rdf:resource="http://purl.org/dc/dcmitype/StillImage" /></cc:Work></rdf:RDF></metadata><defs
     id="defs10"><linearGradient
       id="linearGradient5133"
       gradientUnits="userSpaceOnUse"
       x1="8.3533525"
       x2="8.3533525"
       y1="8.3028736"
       y2="12.261972"><stop
         offset="0.22192921"
         stop-color="#5fb2ff"
         id="stop5129"
         style="stop-color:#774343;stop-opacity:1;" /><stop
         offset="1"
         stop-color="#a2d2ff"
         id="stop5131"
         style="stop-color:#874949;stop-opacity:0;" /></linearGradient><linearGradient
       id="linearGradient5117"
       gradientUnits="userSpaceOnUse"
       x1="8.3533525"
       x2="8.3533525"
       y1="8.3028736"
       y2="12.261972"><stop
         offset="0.33542365"
         stop-color="#5fb2ff"
         id="stop5113"
         style="stop-color:#654444;stop-opacity:1;" /><stop
         offset="1"
         stop-color="#a2d2ff"
         id="stop5115"
         style="stop-color:#472323;stop-opacity:0;" /></linearGradient><linearGradient
       id="linearGradient986"
       gradientUnits="userSpaceOnUse"
       x1="8.3533525"
       x2="8.3533525"
       y1="8.3028736"
       y2="12.261972"><stop
         offset="0.33542365"
         stop-color="#5fb2ff"
         id="stop982"
         style="stop-color:#ffa7a7;stop-opacity:1;" /><stop
         offset="1"
         stop-color="#a2d2ff"
         id="stop984"
         style="stop-color:#fc7f7f;stop-opacity:1;" /></linearGradient></defs><sodipodi:namedview
     pagecolor="#ffffff"
     bordercolor="#666666"
     borderopacity="1"
     objecttolerance="10"
     gridtolerance="10"
     guidetolerance="10"
     inkscape:pageopacity="0"
     inkscape:pageshadow="2"
     inkscape:window-width="1920"
     inkscape:window-height="1009"
     id="namedview8"
     showgrid="true"
     inkscape:zoom="16.000001"
     inkscape:cx="0.46874998"
     inkscape:cy="12.437499"
     inkscape:window-x="-8"
     inkscape:window-y="-8"
     inkscape:window-maximized="1"
     inkscape:current-layer="svg2"
     inkscape:object-paths="false"
     inkscape:snap-smooth-nodes="false"
     inkscape:object-nodes="true"
     inkscape:snap-grids="false"
     inkscape:snap-to-guides="true"
     inkscape:pagecheckerboard="0"
     inkscape:showpageshadow="0"
     inkscape:deskcolor="#d1d1d1"><inkscape:grid
       type="xygrid"
       id="grid4140" /></sodipodi:namedview><path
     id="rect913"
     style="fill:#fc7f7f;fill-opacity:1;stroke-width:3.17302;stroke-linecap:round;paint-order:stroke fill markers"
     d="M 4.2625219,7.3135371 V 8.9961093 H 11.832548 V 7.3135371 Z"
     sodipodi:nodetypes="ccccc" /><rect
     style="fill:none;fill-opacity:1;stroke:#fc7f7f;stroke-width:1.7;stroke-linecap:round;stroke-dasharray:none;stroke-opacity:1;paint-order:stroke fill markers"
     id="rect3461"
     width="14.123877"
     height="14.123877"
     x="0.98140109"
     y="0.98140109" /></svg>)T3DSVG";
		}
		if (p_name == "terrain3d") {
			return R"T3DSVG(<?xml version="1.0" encoding="UTF-8" standalone="no"?>
<svg
   height="16"
   viewBox="0 0 16 16"
   width="16"
   version="1.1"
   id="svg37"
   sodipodi:docname="icon_terrain.svg"
   inkscape:version="1.2.2 (732a01da63, 2022-12-09)"
   xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape"
   xmlns:sodipodi="http://sodipodi.sourceforge.net/DTD/sodipodi-0.dtd"
   xmlns:xlink="http://www.w3.org/1999/xlink"
   xmlns="http://www.w3.org/2000/svg"
   xmlns:svg="http://www.w3.org/2000/svg">
  <defs
     id="defs41">
    <linearGradient
       id="linearGradient5133"
       gradientUnits="userSpaceOnUse"
       x1="8.3533525"
       x2="8.3533525"
       y1="8.3028736"
       y2="12.261972">
      <stop
         offset="0.22192921"
         stop-color="#5fb2ff"
         id="stop5129"
         style="stop-color:#774343;stop-opacity:1;" />
      <stop
         offset="1"
         stop-color="#a2d2ff"
         id="stop5131"
         style="stop-color:#874949;stop-opacity:0;" />
    </linearGradient>
    <linearGradient
       id="linearGradient5117"
       gradientUnits="userSpaceOnUse"
       x1="8.3533525"
       x2="8.3533525"
       y1="8.3028736"
       y2="12.261972">
      <stop
         offset="0.33542365"
         stop-color="#5fb2ff"
         id="stop5113"
         style="stop-color:#654444;stop-opacity:1;" />
      <stop
         offset="1"
         stop-color="#a2d2ff"
         id="stop5115"
         style="stop-color:#472323;stop-opacity:0;" />
    </linearGradient>
    <linearGradient
       id="linearGradient986"
       gradientUnits="userSpaceOnUse"
       x1="8.3533525"
       x2="8.3533525"
       y1="8.3028736"
       y2="12.261972">
      <stop
         offset="0.33542365"
         stop-color="#5fb2ff"
         id="stop982"
         style="stop-color:#ffa7a7;stop-opacity:1;" />
      <stop
         offset="1"
         stop-color="#a2d2ff"
         id="stop984"
         style="stop-color:#fc7f7f;stop-opacity:1;" />
    </linearGradient>
    <radialGradient
       inkscape:collect="always"
       xlink:href="#a"
       id="radialGradient988"
       cx="9.2619724"
       cy="4.4711504"
       fx="9.2619724"
       fy="4.4711504"
       r="5.6057472"
       gradientTransform="matrix(1.117063,1.0590527,-0.47291808,0.66317457,1.0302534,-7.8483143)"
       gradientUnits="userSpaceOnUse" />
    <radialGradient
       inkscape:collect="always"
       xlink:href="#linearGradient986"
       id="radialGradient990"
       cx="4.8324485"
       cy="7.3107424"
       fx="4.8324485"
       fy="7.3107424"
       r="3.2206185"
       gradientTransform="matrix(1.4231892,0.94879179,-0.4953986,0.98793485,1.5766917,-4.6677634)"
       gradientUnits="userSpaceOnUse" />
  </defs>
  <sodipodi:namedview
     id="namedview39"
     pagecolor="#505050"
     bordercolor="#eeeeee"
     borderopacity="1"
     inkscape:showpageshadow="0"
     inkscape:pageopacity="0"
     inkscape:pagecheckerboard="0"
     inkscape:deskcolor="#505050"
     showgrid="false"
     inkscape:zoom="12.59375"
     inkscape:cx="-16.555831"
     inkscape:cy="15.722084"
     inkscape:window-width="1920"
     inkscape:window-height="1009"
     inkscape:window-x="-8"
     inkscape:window-y="-8"
     inkscape:window-maximized="1"
     inkscape:current-layer="g35" />
  <linearGradient
     id="a"
     gradientUnits="userSpaceOnUse"
     x1="8.3533525"
     x2="8.3533525"
     y1="8.3028736"
     y2="12.261972">
    <stop
       offset="0.22192921"
       stop-color="#5fb2ff"
       id="stop974"
       style="stop-color:#fcaaaa;stop-opacity:1;" />
    <stop
       offset="1"
       stop-color="#a2d2ff"
       id="stop28"
       style="stop-color:#fc7f7f;stop-opacity:1;" />
  </linearGradient>
  <g
     transform="matrix(1.1122949,0,0,1.1122949,-0.89835899,-2.0106539)"
     id="g35">
    <path
       d="m 1,11.605747 7,3 7,-3 -7,-3.0000001 z"
       fill="#a2d2ff"
       fill-rule="evenodd"
       id="path31"
       style="fill:#fc7f7f;fill-opacity:1" />
    <path
       d="m 2.3437741,11.365789 c 1,-1.15303 1.1365135,-4.7329648 3.1357756,-4.6703265 1.1608823,0.036371 1.3735517,-4.3501566 3.1261972,-3.2262774 2.5001301,1.6032017 2.8421471,2.9505808 3.5552681,3.8083147 0.863429,1.0385227 0.749621,2.3889247 1.394253,4.0882892 -1.264298,0.828986 -7.0224636,3.616739 -11.2114939,0 z"
       fill="url(#a)"
       id="path33"
       style="fill:url(#radialGradient988);fill-opacity:1;stroke-width:1.07379"
       sodipodi:nodetypes="cssscc" />
    <path
       d="m 2.3437741,11.365789 c 1,-1.15303 1.1869924,-5.2859004 3.1862545,-5.2232621 C 9.7026725,10.196693 7.7762139,9.5750642 9.1776446,13.11518 6.2850732,13.13069 6.266927,12.07401 2.3437741,11.365789 Z"
       fill="url(#a)"
       id="path978"
       style="fill:url(#radialGradient990);fill-opacity:1;stroke-width:1.07379"
       sodipodi:nodetypes="cccc" />
  </g>
</svg>)T3DSVG";
		}
		if (p_name == "texture_paint") {
			return R"T3DSVG(<?xml version="1.0" encoding="UTF-8" standalone="no"?>
<svg
   width="16"
   height="16"
   version="1.1"
   viewBox="0 0 16 16"
   id="svg2"
   inkscape:version="1.2.2 (732a01da63, 2022-12-09)"
   sodipodi:docname="icon_brush.svg"
   xml:space="preserve"
   xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape"
   xmlns:sodipodi="http://sodipodi.sourceforge.net/DTD/sodipodi-0.dtd"
   xmlns="http://www.w3.org/2000/svg"
   xmlns:svg="http://www.w3.org/2000/svg"
   xmlns:rdf="http://www.w3.org/1999/02/22-rdf-syntax-ns#"
   xmlns:cc="http://creativecommons.org/ns#"
   xmlns:dc="http://purl.org/dc/elements/1.1/"><metadata
     id="metadata12"><rdf:RDF><cc:Work
         rdf:about=""><dc:format>image/svg+xml</dc:format><dc:type
           rdf:resource="http://purl.org/dc/dcmitype/StillImage" /></cc:Work></rdf:RDF></metadata><defs
     id="defs10"><inkscape:path-effect
       effect="spiro"
       id="path-effect6172"
       is_visible="true"
       lpeversion="1" /><inkscape:path-effect
       effect="spiro"
       id="path-effect5927"
       is_visible="true"
       lpeversion="1" /><inkscape:path-effect
       effect="spiro"
       id="path-effect5921"
       is_visible="true"
       lpeversion="1" /><inkscape:path-effect
       effect="spiro"
       id="path-effect5163"
       is_visible="true"
       lpeversion="1" /><inkscape:path-effect
       effect="spiro"
       id="path-effect4431"
       is_visible="true"
       lpeversion="1" /><inkscape:path-effect
       effect="spiro"
       id="path-effect4425"
       is_visible="true"
       lpeversion="1" /><inkscape:path-effect
       effect="spiro"
       id="path-effect4419"
       is_visible="true"
       lpeversion="1" /><inkscape:path-effect
       effect="spiro"
       id="path-effect4413"
       is_visible="true"
       lpeversion="1" /><inkscape:path-effect
       effect="spiro"
       id="path-effect4407"
       is_visible="true"
       lpeversion="1" /><inkscape:path-effect
       effect="spiro"
       id="path-effect4401"
       is_visible="true"
       lpeversion="1" /><inkscape:path-effect
       effect="spiro"
       id="path-effect4395"
       is_visible="true"
       lpeversion="1" /><inkscape:path-effect
       effect="spiro"
       id="path-effect4389"
       is_visible="true"
       lpeversion="1" /><inkscape:path-effect
       effect="spiro"
       id="path-effect2931"
       is_visible="true"
       lpeversion="1" /><inkscape:path-effect
       effect="spiro"
       id="path-effect2925"
       is_visible="true"
       lpeversion="1" /><inkscape:path-effect
       effect="spiro"
       id="path-effect3156"
       is_visible="true"
       lpeversion="1" /><inkscape:path-effect
       effect="spiro"
       id="path-effect4245"
       is_visible="true"
       lpeversion="1" /><inkscape:path-effect
       effect="spiro"
       id="path-effect4977"
       is_visible="true"
       lpeversion="1" /><inkscape:path-effect
       effect="spiro"
       id="path-effect3156-0"
       is_visible="true"
       lpeversion="1" /><inkscape:path-effect
       effect="spiro"
       id="path-effect3156-3"
       is_visible="true"
       lpeversion="1" /></defs><sodipodi:namedview
     pagecolor="#ffffff"
     bordercolor="#666666"
     borderopacity="1"
     objecttolerance="10"
     gridtolerance="10"
     guidetolerance="10"
     inkscape:pageopacity="0"
     inkscape:pageshadow="2"
     inkscape:window-width="1920"
     inkscape:window-height="1009"
     id="namedview8"
     showgrid="false"
     inkscape:zoom="22.627418"
     inkscape:cx="-1.5246989"
     inkscape:cy="7.6455917"
     inkscape:window-x="-8"
     inkscape:window-y="-8"
     inkscape:window-maximized="1"
     inkscape:current-layer="svg2"
     inkscape:object-paths="false"
     inkscape:snap-smooth-nodes="false"
     inkscape:object-nodes="true"
     inkscape:snap-grids="false"
     inkscape:snap-to-guides="true"
     inkscape:pagecheckerboard="0"
     inkscape:showpageshadow="0"
     inkscape:deskcolor="#d1d1d1"><inkscape:grid
       type="xygrid"
       id="grid4140" /></sodipodi:namedview><g
     id="g5578"
     transform="translate(-27.379572,-6.4315344)"><path
       fill="none"
       d="M 0,0 H 24 V 24 H 0 Z"
       id="path5566" /></g><path
     style="color:#000000;fill:#fc7f7f;stroke-width:1.04669;stroke-linecap:round;-inkscape-stroke:none;paint-order:stroke fill markers"
     d="M 0,0 V 0.90647294 5.8222656 H 16 V 0 Z"
     id="rect5998"
     sodipodi:nodetypes="cccccc" /><path
     style="fill:none;stroke:#fc7f7f;stroke-width:1.7;stroke-linecap:butt;stroke-linejoin:miter;stroke-dasharray:none;stroke-opacity:1"
     d="m 0.89644665,6.6249995 7.404e-4,2.0000026 7.34802865,-0.0028 -0.016663,7.0027939"
     id="path6170"
     inkscape:path-effect="#path-effect6172"
     inkscape:original-d="m 0.89644665,6.6249995 7.404e-4,2.0000026 7.34802865,-0.0028 -0.016663,7.0027939"
     sodipodi:nodetypes="cccc" /><rect
     style="fill:none;stroke:#fc7f7f;stroke-width:1.44866;stroke-linecap:round;stroke-dasharray:none;stroke-opacity:1;paint-order:stroke fill markers"
     id="rect7902"
     width="2.1763401"
     height="3.3013401"
     x="7.2028828"
     y="11.911829" /><path
     id="path12210"
     style="fill:#fc7f7f;stroke:none;stroke-width:1.8;stroke-linecap:round;paint-order:stroke fill markers;fill-opacity:1"
     d="m 15.21067,10.713897 c 0.280041,1.208799 -0.309734,2.27275 -1.860725,2.405567 -1.152356,0.09868 -2.35276,-1.290185 -1.83455,-2.380469 l 1.827424,-3.8447978 1.867455,3.8158258"
     sodipodi:nodetypes="csscc" /></svg>)T3DSVG";
		}
		if (p_name == "texture_spray") {
			return R"T3DSVG(<?xml version="1.0" encoding="UTF-8" standalone="no"?>
<svg
   width="16"
   height="16"
   version="1.1"
   viewBox="0 0 16 16"
   id="svg2"
   inkscape:version="1.2.2 (732a01da63, 2022-12-09)"
   sodipodi:docname="icon_spray.svg"
   xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape"
   xmlns:sodipodi="http://sodipodi.sourceforge.net/DTD/sodipodi-0.dtd"
   xmlns="http://www.w3.org/2000/svg"
   xmlns:svg="http://www.w3.org/2000/svg"
   xmlns:rdf="http://www.w3.org/1999/02/22-rdf-syntax-ns#"
   xmlns:cc="http://creativecommons.org/ns#"
   xmlns:dc="http://purl.org/dc/elements/1.1/">
  <metadata
     id="metadata12">
    <rdf:RDF>
      <cc:Work
         rdf:about="">
        <dc:format>image/svg+xml</dc:format>
        <dc:type
           rdf:resource="http://purl.org/dc/dcmitype/StillImage" />
      </cc:Work>
    </rdf:RDF>
  </metadata>
  <defs
     id="defs10">
    <inkscape:path-effect
       effect="spiro"
       id="path-effect5927"
       is_visible="true"
       lpeversion="1" />
    <inkscape:path-effect
       effect="spiro"
       id="path-effect5921"
       is_visible="true"
       lpeversion="1" />
    <inkscape:path-effect
       effect="spiro"
       id="path-effect5163"
       is_visible="true"
       lpeversion="1" />
    <inkscape:path-effect
       effect="spiro"
       id="path-effect4431"
       is_visible="true"
       lpeversion="1" />
    <inkscape:path-effect
       effect="spiro"
       id="path-effect4425"
       is_visible="true"
       lpeversion="1" />
    <inkscape:path-effect
       effect="spiro"
       id="path-effect4419"
       is_visible="true"
       lpeversion="1" />
    <inkscape:path-effect
       effect="spiro"
       id="path-effect4413"
       is_visible="true"
       lpeversion="1" />
    <inkscape:path-effect
       effect="spiro"
       id="path-effect4407"
       is_visible="true"
       lpeversion="1" />
    <inkscape:path-effect
       effect="spiro"
       id="path-effect4401"
       is_visible="true"
       lpeversion="1" />
    <inkscape:path-effect
       effect="spiro"
       id="path-effect4395"
       is_visible="true"
       lpeversion="1" />
    <inkscape:path-effect
       effect="spiro"
       id="path-effect4389"
       is_visible="true"
       lpeversion="1" />
    <inkscape:path-effect
       effect="spiro"
       id="path-effect2931"
       is_visible="true"
       lpeversion="1" />
    <inkscape:path-effect
       effect="spiro"
       id="path-effect2925"
       is_visible="true"
       lpeversion="1" />
    <inkscape:path-effect
       effect="spiro"
       id="path-effect3156"
       is_visible="true"
       lpeversion="1" />
    <inkscape:path-effect
       effect="spiro"
       id="path-effect4245"
       is_visible="true"
       lpeversion="1" />
    <inkscape:path-effect
       effect="spiro"
       id="path-effect4977"
       is_visible="true"
       lpeversion="1" />
    <inkscape:path-effect
       effect="spiro"
       id="path-effect3156-0"
       is_visible="true"
       lpeversion="1" />
  </defs>
  <sodipodi:namedview
     pagecolor="#ffffff"
     bordercolor="#666666"
     borderopacity="1"
     objecttolerance="10"
     gridtolerance="10"
     guidetolerance="10"
     inkscape:pageopacity="0"
     inkscape:pageshadow="2"
     inkscape:window-width="1350"
     inkscape:window-height="1032"
     id="namedview8"
     showgrid="false"
     inkscape:zoom="16.000001"
     inkscape:cx="6.7187497"
     inkscape:cy="8.2187496"
     inkscape:window-x="416"
     inkscape:window-y="114"
     inkscape:window-maximized="0"
     inkscape:current-layer="svg2"
     inkscape:object-paths="false"
     inkscape:snap-smooth-nodes="false"
     inkscape:object-nodes="true"
     inkscape:snap-grids="false"
     inkscape:snap-to-guides="true"
     inkscape:pagecheckerboard="0"
     inkscape:showpageshadow="0"
     inkscape:deskcolor="#d1d1d1">
    <inkscape:grid
       type="xygrid"
       id="grid4140" />
  </sodipodi:namedview>
  <path
     style="color:#000000;fill:#fc7f7f;stroke-width:0.984497;stroke-linecap:round;-inkscape-stroke:none;paint-order:stroke fill markers"
     d="m 9.6035156,4.1079549 c -2.2773437,-1.7819601 -4.5546875,-1.7819611 -6.8320312,0 V 16 h 6.8320312 z"
     id="rect5998"
     sodipodi:nodetypes="ccccc" />
  <rect
     style="fill:#fc7f7f;stroke-width:1.98831;stroke-linecap:round;paint-order:stroke fill markers"
     id="rect18851"
     width="2"
     height="3.5053618"
     x="5.1518083"
     y="-6.6613381e-16" />
  <path
     id="rect21898"
     style="color:#000000;fill:#fc7f7f;stroke-width:0.820246;stroke-linecap:round;-inkscape-stroke:none;paint-order:stroke fill markers"
     d="m 9.2663482,1.737417 c 0.9856638,1.499011 1.9671108,3.0012079 2.9554078,4.498229 0.129596,0.1807345 0.373201,0.2662766 0.587273,0.2058973 C 13.089886,6.375442 13.277346,6.0612441 13.202834,5.7819198 13.153979,5.594006 13.011723,5.4501514 12.916859,5.2847971 L 12.446495,4.5680377 c 0.305705,0.2693241 0.605675,0.5461295 0.91492,0.8108347 0.170345,0.1361876 0.422755,0.1504744 0.6099,0.039995 C 14.221419,5.284062 14.323718,4.9414726 14.188563,4.6908497 14.095136,4.514684 13.914161,4.4111184 13.776931,4.2726444 l -0.862797,-0.769052 c 0.480066,0.1466402 0.957864,0.302757 1.439343,0.4434946 0.211234,0.053169 0.446281,-0.037954 0.571049,-0.2155776 0.172465,-0.2266808 0.123155,-0.582066 -0.104878,-0.753897 C 14.657643,2.8559617 14.44757,2.8347395 14.26184,2.7646408 L 13.623537,2.5660451 c 0.397915,0.013597 0.796074,0.036445 1.193839,0.044361 0.218703,-0.00317 0.424086,-0.1528244 0.497606,-0.3583144 0.108876,-0.267256 -0.03738,-0.6023286 -0.308191,-0.7041422 -0.185137,-0.069538 -0.388337,-0.037843 -0.58178,-0.056867 L 9.5457739,1.2966106 C 9.0122214,1.2362303 9.1688123,1.4920408 9.2663482,1.737417 Z"
     sodipodi:nodetypes="cccccccccccccccccccccc" />
</svg>)T3DSVG";
		}
		if (p_name == "wetness") {
			return R"T3DSVG(<?xml version="1.0" encoding="utf-8"?>
<!-- Generator: Adobe Illustrator 16.0.3, SVG Export Plug-In . SVG Version: 6.00 Build 0)  -->
<!DOCTYPE svg PUBLIC "-//W3C//DTD SVG 1.1//EN" "http://www.w3.org/Graphics/SVG/1.1/DTD/svg11.dtd">
<svg version="1.1"
	 id="svg2" xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape" xmlns:sodipodi="http://sodipodi.sourceforge.net/DTD/sodipodi-0.dtd" xmlns:svg="http://www.w3.org/2000/svg" xmlns:rdf="http://www.w3.org/1999/02/22-rdf-syntax-ns#" xmlns:cc="http://creativecommons.org/ns#" xmlns:dc="http://purl.org/dc/elements/1.1/" sodipodi:docname="icon_color.svg" inkscape:version="1.2.2 (732a01da63, 2022-12-09)"
	 xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink" x="0px" y="0px" width="16px" height="16px"
	 viewBox="0 0 16 16" enable-background="new 0 0 16 16" xml:space="preserve">
<defs>
	
	<inkscape:path-effect  lpeversion="1" effect="spiro" is_visible="true" id="path-effect8712"></inkscape:path-effect>
	
		<inkscape:path-effect  scale_width="1" miter_limit="4" linejoin_type="spiro" sort_points="true" not_jump="true" offset_points="0.86174895,0.26516503" lpeversion="1" effect="powerstroke" is_visible="true" id="path-effect8643" end_linecap_type="round" start_linecap_type="round" interpolator_beta="0.75" interpolator_type="CentripetalCatmullRom">
		</inkscape:path-effect>
	
		<inkscape:path-effect  step="1" helper_size="0" smooth_angles="0" threshold="0.0028332064" steps="1" lpeversion="1" effect="simplify" is_visible="true" id="path-effect8641" simplify_just_coalesce="false" simplify_individual_paths="false">
		</inkscape:path-effect>
	<inkscape:path-effect  lpeversion="1" effect="spiro" is_visible="true" id="path-effect5927"></inkscape:path-effect>
	<inkscape:path-effect  lpeversion="1" effect="spiro" is_visible="true" id="path-effect5921"></inkscape:path-effect>
	<inkscape:path-effect  lpeversion="1" effect="spiro" is_visible="true" id="path-effect5163"></inkscape:path-effect>
	<inkscape:path-effect  lpeversion="1" effect="spiro" is_visible="true" id="path-effect4431"></inkscape:path-effect>
	<inkscape:path-effect  lpeversion="1" effect="spiro" is_visible="true" id="path-effect4425"></inkscape:path-effect>
	<inkscape:path-effect  lpeversion="1" effect="spiro" is_visible="true" id="path-effect4419"></inkscape:path-effect>
	<inkscape:path-effect  lpeversion="1" effect="spiro" is_visible="true" id="path-effect4413"></inkscape:path-effect>
	<inkscape:path-effect  lpeversion="1" effect="spiro" is_visible="true" id="path-effect4407"></inkscape:path-effect>
	<inkscape:path-effect  lpeversion="1" effect="spiro" is_visible="true" id="path-effect4401"></inkscape:path-effect>
	<inkscape:path-effect  lpeversion="1" effect="spiro" is_visible="true" id="path-effect4395"></inkscape:path-effect>
	<inkscape:path-effect  lpeversion="1" effect="spiro" is_visible="true" id="path-effect4389"></inkscape:path-effect>
	<inkscape:path-effect  lpeversion="1" effect="spiro" is_visible="true" id="path-effect2931"></inkscape:path-effect>
	<inkscape:path-effect  lpeversion="1" effect="spiro" is_visible="true" id="path-effect2925"></inkscape:path-effect>
	<inkscape:path-effect  lpeversion="1" effect="spiro" is_visible="true" id="path-effect3156"></inkscape:path-effect>
	<inkscape:path-effect  lpeversion="1" effect="spiro" is_visible="true" id="path-effect4245"></inkscape:path-effect>
	<inkscape:path-effect  lpeversion="1" effect="spiro" is_visible="true" id="path-effect4977"></inkscape:path-effect>
	<inkscape:path-effect  lpeversion="1" effect="spiro" is_visible="true" id="path-effect3156-0"></inkscape:path-effect>
</defs>
<sodipodi:namedview  inkscape:cy="9.4133584" inkscape:cx="7.5793003" inkscape:zoom="22.627418" showgrid="false" guidetolerance="10" gridtolerance="10" objecttolerance="10" borderopacity="1" bordercolor="#666666" pagecolor="#ffffff" id="namedview8" inkscape:deskcolor="#d1d1d1" inkscape:showpageshadow="0" inkscape:pagecheckerboard="0" inkscape:snap-to-guides="true" inkscape:snap-grids="false" inkscape:object-nodes="true" inkscape:snap-smooth-nodes="false" inkscape:object-paths="false" inkscape:current-layer="svg2" inkscape:window-maximized="1" inkscape:window-y="-8" inkscape:window-x="-8" inkscape:window-height="1009" inkscape:window-width="1920" inkscape:pageshadow="2" inkscape:pageopacity="0">
	<inkscape:grid  type="xygrid" id="grid4140"></inkscape:grid>
</sodipodi:namedview>
<path id="path34808" fill="none" d="M-0.761-0.199h17.523v17.523H-0.761V-0.199z"/>
<path id="path34810" sodipodi:nodetypes="cccsc" fill="#65C1ED" d="M3.354,4.646L8,0l4.646,4.646
	c4.14,4.14,1.207,11.217-4.646,11.217S-0.786,8.786,3.354,4.646z"/>
</svg>)T3DSVG";
		}
		return nullptr;
	}
};
