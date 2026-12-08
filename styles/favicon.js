let lightSchemeIcon, darkSchemeIcon, matcher;

document.addEventListener('DOMContentLoaded', function() {
  lightSchemeIcon = document.querySelector('link#light-scheme-icon');
  darkSchemeIcon = document.querySelector('link#dark-scheme-icon');
  matcher = window.matchMedia('(prefers-color-scheme: dark)');
  matcher.addEventListener("change", onUpdate);
  onUpdate(); // Call initially to set up the correct favicon
});

function onUpdate() {
  if (matcher.matches) {
    lightSchemeIcon.remove();
    document.head.append(darkSchemeIcon);
  } else {
    document.head.append(lightSchemeIcon);
    darkSchemeIcon.remove();
  }
}
