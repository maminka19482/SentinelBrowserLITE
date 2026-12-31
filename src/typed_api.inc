R"JS(
/* ---------- CSS Typed OM ---------- */
var relativeUnits = ('em ex cap ch ic lh rem rex rcap rch ric rlh vw vh vi vb vmin vmax ' +
  'svw svh svi svb svmin svmax lvw lvh lvi lvb lvmin lvmax dvw dvh dvi dvb dvmin dvmax ' +
  'cqw cqh cqi cqb cqmin cqmax').split(' ');
var factoryUnits = relativeUnits.concat('number percent cm mm Q in pt pc px deg grad rad turn s ms Hz kHz dpi dpcm dppx fr'.split(' '));
const typed = lazyAPI('typedAPI', load => load(B,cssName,parseStyle,computedValue,styleOf,DOMRect,relativeUnits),
  ['CSSStyleValue', 'CSSUnitValue', 'CSSKeywordValue', 'CSSUnparsedValue', 'CSSVariableReferenceValue',
 'CSSColorValue', 'CSSRGB', 'CSSHSL', 'CSSHWB', 'CSSLab', 'CSSLCH', 'CSSOKLab', 'CSSOKLCH', 'CSSColor',
 'DOMMatrixReadOnly', 'DOMMatrix', 'DOMPointReadOnly', 'DOMPoint', 'DOMQuad',
 'CSSTransformComponent', 'CSSTransformValue', 'CSSTranslate', 'CSSScale', 'CSSRotate', 'CSSSkew', 'CSSSkewX', 'CSSSkewY',
 'CSSPerspective', 'CSSMatrixComponent',
 'CSSImageValue', 'CSSNumericValue', 'CSSNumericArray', 'CSSMathValue', 'CSSMathSum', 'CSSMathProduct',
 'CSSMathNegate', 'CSSMathInvert', 'CSSMathMin', 'CSSMathMax', 'CSSMathClamp',
 'StylePropertyMapReadOnly', 'StylePropertyMap']);
for (const name of factoryUnits) {
  g.CSS[name] = function (v) { return new (typed().CSSUnitValue)(v,name); };
}
Object.defineProperty(CSSStyleRule.prototype, 'styleMap', {
  get() {
    if (!this._styleMap) {
      this._styleMap = Object.create(typed().StylePropertyMap.prototype);
      this._styleMap._element = ruleStyleHost(this);
    }
    return this._styleMap;
  }
});
Object.defineProperties(Element.prototype, {
  attributeStyleMap: {
    get: function () {
      if (!this._attributeStyleMap) {
        var map = Object.create(typed().StylePropertyMap.prototype);
        map._element = this;
        map._computed = false;
        this._attributeStyleMap = map;
      }
      return this._attributeStyleMap;
    }
  },
  computedStyleMap: {
    value: function () {
      if (!this._computedStyleMap) {
        var map = Object.create(typed().StylePropertyMapReadOnly.prototype);
        map._element = this;
        map._computed = true;
        this._computedStyleMap = map;
      }
      return this._computedStyleMap;
    }
  }
});

)JS"
